#include <std_include.hpp>

#include "finally.hpp"
#include "nt.hpp"
#include "string.hpp"
#include "system_report.hpp"

#include <regex>
#include <wbemidl.h>
#include <winevt.h>

#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "wevtapi.lib")

namespace utils::system_report
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		constexpr uint64_t ticks_per_day = 24ull * 60 * 60 * 10'000'000;

		rapidjson::Value to_json(const std::string& text, allocator& alloc)
		{
			return { text.data(), static_cast<rapidjson::SizeType>(text.size()), alloc };
		}

		rapidjson::Value to_json(const std::wstring_view text, allocator& alloc)
		{
			return to_json(string::to_utf8(text), alloc);
		}

		// WMI

		struct field
		{
			const char* key;
			const wchar_t* property;
		};

		rapidjson::Value to_json(const VARIANT& value, allocator& alloc)
		{
			switch (value.vt)
			{
			case VT_BSTR:
			{
				// also 64-bit numbers, WMI returns those as text
				auto text = string::to_utf8({ value.bstrVal, SysStringLen(value.bstrVal) });
				string::trim(text);
				return to_json(text, alloc);
			}
			case VT_I4:
				// every numeric property we read is a uint32, which WMI returns as a signed number
				return rapidjson::Value(static_cast<unsigned>(value.lVal));
			default:
				return {};
			}
		}

		ComPtr<IWbemServices> connect_wmi()
		{
			ComPtr<IWbemLocator> locator;
			ComPtr<IWbemServices> services;
			if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator))))
			{
				return {};
			}

			const auto name = SysAllocString(L"ROOT\\CIMV2");
			const auto _ = finally([&] { SysFreeString(name); });
			if (FAILED(locator->ConnectServer(name, nullptr, nullptr, nullptr,
				WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, &services)))
			{
				return {};
			}
			CoSetProxyBlanket(services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
				RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
			return services;
		}

		rapidjson::Value query_wmi(IWbemServices* services, const wchar_t* wmi_class,
			const std::initializer_list<field> fields, allocator& alloc)
		{
			rapidjson::Value rows(rapidjson::kArrayType);
			if (!services)
			{
				return rows;
			}

			const auto language = SysAllocString(L"WQL");
			const auto query = SysAllocString(std::format(L"SELECT * FROM {}", wmi_class).c_str());
			const auto _ = finally([&]
			{
				SysFreeString(language);
				SysFreeString(query);
			});

			ComPtr<IEnumWbemClassObject> objects;
			if (FAILED(services->ExecQuery(language, query,
				WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &objects)))
			{
				printf("Could not query %ls\n", wmi_class);
				return rows;
			}
			CoSetProxyBlanket(objects.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
				RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

			// a damaged WMI repository can stall, don't let it hold up the report
			constexpr auto timeout_ms = 10'000;
			ComPtr<IWbemClassObject> object;
			ULONG count = 0;
			while (objects->Next(timeout_ms, 1, object.ReleaseAndGetAddressOf(), &count) == WBEM_S_NO_ERROR && count)
			{
				rapidjson::Value row(rapidjson::kObjectType);
				for (const auto& [key, property] : fields)
				{
					VARIANT value;
					VariantInit(&value);
					object->Get(property, 0, &value, nullptr, nullptr);
					row.AddMember(rapidjson::StringRef(key), to_json(value, alloc), alloc);
					VariantClear(&value);
				}
				rows.PushBack(row, alloc);
			}
			return rows;
		}

		rapidjson::Value displays(allocator& alloc)
		{
			rapidjson::Value rows(rapidjson::kArrayType);

			DISPLAY_DEVICEW device{};
			device.cb = sizeof(device);
			for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i)
			{
				DEVMODEW mode{};
				mode.dmSize = sizeof(mode);
				if (!(device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)
					|| !EnumDisplaySettingsW(device.DeviceName, ENUM_CURRENT_SETTINGS, &mode))
				{
					continue;
				}

				rapidjson::Value row(rapidjson::kObjectType);
				row.AddMember("device_name", to_json(std::wstring_view{ device.DeviceName }, alloc), alloc);
				row.AddMember("device_string", to_json(std::wstring_view{ device.DeviceString }, alloc), alloc);
				row.AddMember("width", static_cast<unsigned>(mode.dmPelsWidth), alloc);
				row.AddMember("height", static_cast<unsigned>(mode.dmPelsHeight), alloc);
				row.AddMember("refresh_rate", static_cast<unsigned>(mode.dmDisplayFrequency), alloc);
				row.AddMember("position_x", static_cast<int>(mode.dmPosition.x), alloc);
				row.AddMember("position_y", static_cast<int>(mode.dmPosition.y), alloc);
				row.AddMember("primary", (device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0, alloc);
				rows.PushBack(row, alloc);
			}
			return rows;
		}

		// powercfg

		std::string decode_console_output(const std::string& data)
		{
			for (const auto& [code_page, flags] : { std::pair<UINT, DWORD>{ CP_UTF8, MB_ERR_INVALID_CHARS },
				{ GetOEMCP(), 0 } })
			{
				const auto size = MultiByteToWideChar(code_page, flags, data.data(), static_cast<int>(data.size()), nullptr, 0);
				if (size > 0)
				{
					std::wstring text(size, L'\0');
					MultiByteToWideChar(code_page, flags, data.data(), static_cast<int>(data.size()), text.data(), size);
					return string::to_utf8(text);
				}
			}
			return {};
		}

		// Everything a process writes until it exits. Throws when it takes too long.
		std::string read_output(const HANDLE process, const HANDLE pipe)
		{
			constexpr auto timeout_ms = 10'000;
			const auto start = GetTickCount64();

			std::string data;
			while (true)
			{
				// checked before reading, so output written right before the exit isn't missed
				const auto exited = WaitForSingleObject(process, 20) == WAIT_OBJECT_0;

				DWORD size = 0;
				while (PeekNamedPipe(pipe, nullptr, 0, nullptr, &size, nullptr) && size)
				{
					std::string chunk(size, '\0');
					if (!ReadFile(pipe, chunk.data(), size, &size, nullptr))
					{
						break;
					}
					data.append(chunk, 0, size);
				}

				if (exited)
				{
					return data;
				}
				if (GetTickCount64() - start > timeout_ms)
				{
					TerminateProcess(process, 1);
					throw std::runtime_error("powercfg timed out");
				}
			}
		}

		std::string run_powercfg()
		{
			wchar_t windows[MAX_PATH]{};
			if (!GetSystemWindowsDirectoryW(windows, MAX_PATH))
			{
				throw std::runtime_error("no Windows directory");
			}
			// the 32-bit powercfg can't name every setting, Sysnative is the 64-bit System32
			std::error_code error;
			auto exe = std::filesystem::path(windows) / "Sysnative" / "powercfg.exe";
			if (!std::filesystem::exists(exe, error))
			{
				exe = std::filesystem::path(windows) / "System32" / "powercfg.exe";
			}

			SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
			HANDLE read_end{}, write_end{};
			if (!CreatePipe(&read_end, &write_end, &inherit, 0))
			{
				throw std::runtime_error(std::format("CreatePipe failed ({})", GetLastError()));
			}
			const nt::handle<> output(read_end);
			const nt::handle<> input(write_end);
			SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0);

			STARTUPINFOW startup{};
			startup.cb = sizeof(startup);
			startup.dwFlags = STARTF_USESTDHANDLES;
			startup.hStdOutput = input;
			startup.hStdError = input;
			PROCESS_INFORMATION process{};
			std::wstring command = L"powercfg /query";
			if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
				nullptr, nullptr, &startup, &process))
			{
				throw std::runtime_error(std::format("could not start powercfg ({})", GetLastError()));
			}
			const nt::handle<> thread(process.hThread);
			const nt::handle<> running(process.hProcess);

			const auto data = read_output(running, output);
			DWORD code = 1;
			GetExitCodeProcess(running, &code);
			if (code)
			{
				throw std::runtime_error(std::format("powercfg exited with code {}", code));
			}
			return decode_console_output(data);
		}

		// Windows translates all of the text, so this relies on the GUIDs, the indentation and the order:
		// the last two values of a setting are the current AC and DC ones.
		rapidjson::Value parse_powercfg(const std::string& text, allocator& alloc)
		{
			static const std::regex guid_line(
				R"(^(\s*).*?\b([0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12})(?:\s+\((.*)\))?$)");
			static const std::regex value_line(R"((0x[0-9a-fA-F]+)$)");

			// members are looked up again on every use, adding one moves the others
			rapidjson::Value schemes(rapidjson::kObjectType);
			std::string scheme, subgroup, setting;

			const auto add = [&](rapidjson::Value& parent, const std::string& guid, const std::string& name,
				const char* children)
			{
				if (parent.HasMember(guid.c_str()))
				{
					return;
				}
				rapidjson::Value item(rapidjson::kObjectType);
				item.AddMember("name", to_json(name, alloc), alloc);
				if (children)
				{
					item.AddMember(rapidjson::StringRef(children), rapidjson::Value(rapidjson::kObjectType), alloc);
				}
				else
				{
					item.AddMember("ac_value", rapidjson::Value(), alloc);
					item.AddMember("dc_value", rapidjson::Value(), alloc);
					rapidjson::Value interpretation(rapidjson::kObjectType);
					interpretation.AddMember("ac", rapidjson::Value(), alloc);
					interpretation.AddMember("dc", rapidjson::Value(), alloc);
					item.AddMember("interpretation", interpretation, alloc);
				}
				parent.AddMember(to_json(guid, alloc), item, alloc);
			};

			std::istringstream lines(text);
			for (std::string line; std::getline(lines, line);)
			{
				line.erase(line.find_last_not_of(" \t\r") + 1);

				std::smatch match;
				if (std::regex_match(line, match, guid_line))
				{
					const auto indent = match[1].length();
					const auto guid = match[2].str();
					const auto name = match[3].str();
					if (indent == 0)
					{
						add(schemes, guid, name, "subgroups");
						scheme = guid;
						subgroup.clear();
						setting.clear();
					}
					else if (indent <= 2 && !scheme.empty())
					{
						add(schemes[scheme.c_str()]["subgroups"], guid, name, "settings");
						subgroup = guid;
						setting.clear();
					}
					else if (indent > 2 && !subgroup.empty())
					{
						add(schemes[scheme.c_str()]["subgroups"][subgroup.c_str()]["settings"], guid, name, nullptr);
						setting = guid;
					}
				}
				else if (!setting.empty() && std::regex_search(line, match, value_line))
				{
					auto& target = schemes[scheme.c_str()]["subgroups"][subgroup.c_str()]["settings"][setting.c_str()];
					auto& numbers = target["interpretation"];
					const auto value = match[1].str();
					target["ac_value"] = target["dc_value"];
					target["dc_value"] = to_json(value, alloc);
					numbers["ac"] = numbers["dc"];
					numbers["dc"].SetUint64(std::strtoull(value.c_str(), nullptr, 16));
				}
			}
			return schemes;
		}

		// event log

		uint64_t to_ticks(const FILETIME& time)
		{
			return (static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
		}

		std::wstring format_ticks(const uint64_t ticks)
		{
			const FILETIME time{ static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32) };
			SYSTEMTIME utc{};
			FileTimeToSystemTime(&time, &utc);
			return std::format(L"{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.000Z",
				utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond);
		}

		std::wstring time_filter(const std::optional<SYSTEMTIME>& local_time)
		{
			SYSTEMTIME utc{};
			FILETIME time{};
			if (local_time && TzSpecificLocalTimeToSystemTime(nullptr, &*local_time, &utc)
				&& SystemTimeToFileTime(&utc, &time))
			{
				const auto day = to_ticks(time) / ticks_per_day * ticks_per_day;
				return std::format(L"@SystemTime >= '{}' and @SystemTime < '{}'",
					format_ticks(day), format_ticks(day + ticks_per_day));
			}

			GetSystemTimeAsFileTime(&time);
			return std::format(L"@SystemTime >= '{}'", format_ticks(to_ticks(time) - 14 * ticks_per_day));
		}

		std::wstring to_lower(std::wstring text)
		{
			CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
			return text;
		}

		std::wstring render_event(const EVT_HANDLE event)
		{
			DWORD size = 0, properties = 0;
			EvtRender(nullptr, event, EvtRenderEventXml, 0, nullptr, &size, &properties);
			std::wstring xml(size / sizeof(wchar_t), L'\0');
			if (!size || !EvtRender(nullptr, event, EvtRenderEventXml, size, xml.data(), &size, &properties))
			{
				return {};
			}
			xml.resize(std::wcslen(xml.c_str()));
			return xml;
		}
	}

	rapidjson::Value hardware(allocator& alloc)
	{
		const auto services = connect_wmi();

		rapidjson::Value report(rapidjson::kObjectType);
		report.AddMember("cpu", query_wmi(services.Get(), L"Win32_Processor", {
			{ "name", L"Name" },
			{ "cores", L"NumberOfCores" },
			{ "logical_processors", L"NumberOfLogicalProcessors" },
			{ "max_clock_mhz", L"MaxClockSpeed" },
			{ "manufacturer", L"Manufacturer" },
		}, alloc), alloc);
		report.AddMember("gpu", query_wmi(services.Get(), L"Win32_VideoController", {
			{ "name", L"Name" },
			{ "driver_version", L"DriverVersion" },
			{ "video_ram_bytes", L"AdapterRAM" },
			{ "video_processor", L"VideoProcessor" },
			{ "pnp_device_id", L"PNPDeviceID" },
		}, alloc), alloc);
		report.AddMember("ram", query_wmi(services.Get(), L"Win32_PhysicalMemory", {
			{ "capacity_bytes", L"Capacity" },
			{ "speed_mhz", L"Speed" },
			{ "manufacturer", L"Manufacturer" },
			{ "part_number", L"PartNumber" },
		}, alloc), alloc);

		auto systems = query_wmi(services.Get(), L"Win32_OperatingSystem", {
			{ "name", L"Caption" },
			{ "version", L"Version" },
			{ "build_number", L"BuildNumber" },
			{ "architecture", L"OSArchitecture" },
		}, alloc);
		report.AddMember("os", systems.Empty() ? rapidjson::Value(rapidjson::kObjectType)
			: rapidjson::Value(systems[0], alloc), alloc);
		report.AddMember("display", displays(alloc), alloc);
		return report;
	}

	rapidjson::Value power_settings(allocator& alloc)
	{
		std::string raw;
		try
		{
			raw = run_powercfg();
		}
		catch (const std::exception& e)
		{
			raw = std::format("error: {}", e.what());
		}

		rapidjson::Value report(rapidjson::kObjectType);
		report.AddMember("parsed", parse_powercfg(raw, alloc), alloc);
		report.AddMember("raw", to_json(raw, alloc), alloc);
		return report;
	}

	std::vector<std::string> crash_events(const std::filesystem::path& path,
		const std::optional<SYSTEMTIME>& local_time)
	{
		// 1000: application error, 1001: Windows Error Reporting, 1002: application hang
		const auto query = std::format(
			L"*[System[(EventID=1000 or EventID=1001 or EventID=1002) and TimeCreated[{}]]]", time_filter(local_time));

		std::vector<std::string> events;
		const auto results = EvtQuery(nullptr, L"Application", query.c_str(),
			EvtQueryChannelPath | EvtQueryReverseDirection);
		if (!results)
		{
			printf("Could not query the event log (error %lu)\n", GetLastError());
			return events;
		}
		const auto _ = finally([&] { EvtClose(results); });

		// as spelled in XML, ending in a separator so "Plutonium" doesn't match "Plutonium-staging"
		const auto wanted = to_lower(string::from_utf8(
			string::replace(string::to_utf8((path / "").native()), "&", "&amp;")));
		constexpr auto timeout_ms = 10'000;
		std::array<EVT_HANDLE, 16> batch{};
		DWORD count = 0;
		while (EvtNext(results, static_cast<DWORD>(batch.size()), batch.data(), timeout_ms, 0, &count))
		{
			for (DWORD i = 0; i < count; ++i)
			{
				const auto xml = render_event(batch[i]);
				EvtClose(batch[i]);
				if (to_lower(xml).find(wanted) != std::wstring::npos)
				{
					events.push_back("<?xml version='1.0' encoding='utf-8'?>\n" + string::to_utf8(xml));
				}
			}
		}
		return events;
	}
}
