#include <std_include.hpp>

#include "steam_shortcut_store.hpp"
#include "steam.hpp"

#include <components/localization.hpp>
#include <TlHelp32.h>
#include <regex>

namespace utils::steam
{
	namespace
	{
		std::string environment(const wchar_t* name)
		{
			const auto size = GetEnvironmentVariableW(name, nullptr, 0);
			if (!size)
			{
				return {};
			}
			std::wstring value(size, L'\0');
			const auto count = GetEnvironmentVariableW(name, value.data(), size);
			if (!count || count >= size)
			{
				return {};
			}
			value.resize(count);
			return io::path_to_utf8(value);
		}

		std::filesystem::path from_unix_path(const std::string& path)
		{
			using convert = wchar_t* (__cdecl*)(const char*);
			const auto convert_path = reinterpret_cast<convert>(
				GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_dos_file_name"));
			if (convert_path && !path.empty())
			{
				if (auto* value = convert_path(path.c_str()))
				{
					std::filesystem::path result(value);
					HeapFree(GetProcessHeap(), 0, value);
					return result;
				}
			}
			return {};
		}

		std::string to_unix_path(const std::filesystem::path& path)
		{
			using convert = char* (__cdecl*)(const wchar_t*);
			const auto convert_path = reinterpret_cast<convert>(
				GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_unix_file_name"));
			if (convert_path)
			{
				if (auto* value = convert_path(path.c_str()))
				{
					std::string result(value);
					HeapFree(GetProcessHeap(), 0, value);
					return result;
				}
			}
			return {};
		}

		struct shortcut_command
		{
			std::string executable, directory, prefix;
		};

		shortcut_command command_for(const std::filesystem::path& directory)
		{
			std::array<wchar_t, MAX_PATH> system_directory{};
			const auto size = GetSystemDirectoryW(system_directory.data(), static_cast<UINT>(system_directory.size()));
			if (!size || size >= system_directory.size())
			{
				throw std::runtime_error(localization::c_str(localization::entry::steam_err_no_cmd));
			}
			const auto cmd = std::filesystem::path(system_directory.data()) / "cmd.exe";
			if (!under_wine())
			{
				return { io::path_to_utf8(cmd), io::path_to_utf8(directory), {} };
			}

			auto target = to_unix_path(cmd);
			const auto start_dir = to_unix_path(directory);
			auto compat_data = environment(L"STEAM_COMPAT_DATA_PATH");
			if (compat_data.empty())
			{
				const auto prefix_end = target.find("/pfx/drive_c/");
				if (prefix_end != std::string::npos)
				{
					compat_data = target.substr(0, prefix_end);
				}
			}
			if (target.empty() || start_dir.empty() || compat_data.empty())
			{
				throw std::runtime_error(localization::c_str(localization::entry::steam_err_proton_prefix));
			}
			// Prefer the prefix's cmd.exe over a symlink target inside a specific Proton version.
			const auto prefix_cmd = compat_data + "/pfx/drive_c/windows/system32/cmd.exe";
			const auto dos_cmd = from_unix_path(prefix_cmd);
			if (!dos_cmd.empty() && std::filesystem::is_regular_file(dos_cmd))
			{
				target = prefix_cmd;
			}
			const auto quoted = "'" + string::replace(compat_data, "'", "'\"'\"'") + "'";
			return { target, start_dir, "STEAM_COMPAT_DATA_PATH=" + quoted + " %command% " };
		}

		struct key
		{
			char type = 0;
			std::string name, bytes;
			std::vector<key> children;

			key* find(const std::string& field)
			{
				const auto it = std::ranges::find_if(children, [&](const key& entry)
				{
					return _stricmp(entry.name.c_str(), field.c_str()) == 0;
				});
				return it == children.end() ? nullptr : &*it;
			}

			void set(std::string field, const char value_type, std::string value_bytes)
			{
				if (auto* entry = find(field))
				{
					entry->type = value_type;
					entry->bytes = std::move(value_bytes);
					entry->children.clear();
				}
				else
				{
					children.push_back({ value_type, std::move(field), std::move(value_bytes), {} });
				}
			}

			void set_string(std::string field, std::string value)
			{
				set(std::move(field), 1, value + '\0');
			}
		};

		[[noreturn]] void bad_vdf()
		{
			throw std::runtime_error(localization::c_str(localization::entry::steam_err_unsupported_vdf));
		}

		std::string_view take(std::string_view& data, const size_t size)
		{
			if (data.size() < size)
			{
				bad_vdf();
			}
			const auto value = data.substr(0, size);
			data.remove_prefix(size);
			return value;
		}

		std::string_view take_string(std::string_view& data)
		{
			const auto end = data.find('\0');
			if (end == std::string_view::npos)
			{
				bad_vdf();
			}
			return take(data, end + 1);
		}

		std::vector<key> read_keys(std::string_view& data, const unsigned depth = 0)
		{
			if (depth > 32)
			{
				bad_vdf();
			}
			std::vector<key> result;
			for (auto type = take(data, 1).front(); type != 8; type = take(data, 1).front())
			{
				const auto name = take_string(data);
				key entry{ type, std::string(name.substr(0, name.size() - 1)), {}, {} };
				switch (type)
				{
				case 0: entry.children = read_keys(data, depth + 1); break;
				case 1: entry.bytes = take_string(data); break;
				case 2: case 3: case 4: case 6: entry.bytes = take(data, 4); break;
				case 7: case 10: entry.bytes = take(data, 8); break;
				default: bad_vdf();
				}
				result.push_back(std::move(entry));
			}
			return result;
		}

		void write_keys(const std::vector<key>& entries, std::string& data)
		{
			for (const auto& entry : entries)
			{
				data += entry.type;
				data += entry.name;
				data += '\0';
				if (entry.type == 0)
				{
					write_keys(entry.children, data);
				}
				else
				{
					data += entry.bytes;
				}
			}
			data += '\x08';
		}

		std::filesystem::path profile(const std::filesystem::path& root, const bool required)
		{
			const auto userdata = root / "userdata";
			const auto shortcuts_path = [&](const std::uint32_t id)
			{
				return userdata / std::to_string(id) / "config" / "shortcuts.vdf";
			};
			std::array<char, 256> auto_login{};
			if (!under_wine())
			{
				DWORD active = 0;
				DWORD size = sizeof(active);
				if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess",
					L"ActiveUser", RRF_RT_REG_DWORD, nullptr, &active, &size) == ERROR_SUCCESS && active)
				{
					return shortcuts_path(active);
				}

				size = sizeof(auto_login);
				if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "AutoLoginUser",
					RRF_RT_REG_SZ, nullptr, auto_login.data(), &size) != ERROR_SUCCESS)
				{
					auto_login.front() = '\0';
				}
			}

			const auto users = io::read_file((root / "config" / "loginusers.vdf").wstring());
			// Values can contain escaped quotes and braces. Match a complete SteamID64 object.
			static const std::regex account(
				R"vdf("(\d{17})"\s*\{((?:\s|"(?:[^"\\]|\\.)*")*)\})vdf");
			static const std::regex recent(R"vdf("MostRecent"\s*"1")vdf", std::regex::icase);
			static const std::regex automatic(R"vdf("AutoLogin"\s*"1")vdf", std::regex::icase);
			static const std::regex account_name(R"vdf("AccountName"\s*"([^"]*)")vdf", std::regex::icase);
			std::filesystem::path remembered;
			for (auto it = std::sregex_iterator(users.begin(), users.end(), account);
				it != std::sregex_iterator(); ++it)
			{
				const auto path = shortcuts_path(static_cast<std::uint32_t>(std::stoull((*it)[1].str())));
				const auto properties = (*it)[2].str();
				if (std::regex_search(properties, recent))
				{
					return path;
				}
				std::smatch name;
				if (auto_login.front() && std::regex_search(properties, name, account_name)
					&& _stricmp(name[1].str().c_str(), auto_login.data()) == 0)
				{
					remembered = path;
				}
				// Steam can leave out MostRecent and only mark the account it signs in to when only a single account is marked for autologin
				else if (remembered.empty() && std::regex_search(properties, automatic))
				{
					remembered = path;
				}
			}
			if (!remembered.empty())
			{
				return remembered;
			}

			// A single local profile is unambiguous even when loginusers.vdf is absent
			std::filesystem::path only;
			if (std::filesystem::is_directory(userdata))
			{
				for (const auto& entry : std::filesystem::directory_iterator(userdata))
				{
					// Steam's "0" folder doesn't belong to an account
					const auto id = entry.path().filename().string();
					if (entry.is_directory() && string::is_numeric(id) && id != "0")
					{
						if (!only.empty())
						{
							if (!required)
							{
								return {};
							}
							throw std::runtime_error(localization::c_str(localization::entry::steam_err_sign_in_account));
						}
						only = entry.path();
					}
				}
			}
			if (only.empty())
			{
				if (!required)
				{
					return {};
				}
				throw std::runtime_error(localization::c_str(localization::entry::steam_err_sign_in_once));
			}
			return only / "config" / "shortcuts.vdf";
		}

		bool is_running(const std::filesystem::path& root)
		{
			if (under_wine())
			{
				const auto proc = from_unix_path("/proc");
				if (proc.empty())
				{
					throw std::runtime_error(localization::c_str(localization::entry::steam_err_check_running));
				}
				for (const auto& pid : std::filesystem::directory_iterator(proc))
				{
					if (string::is_numeric(pid.path().filename().string()))
					{
						std::ifstream comm(pid.path() / "comm");
						std::string name;
						if (std::getline(comm, name) && name == "steam")
						{
							return true;
						}
					}
				}
				return false;
			}

			const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
			if (snapshot == INVALID_HANDLE_VALUE)
			{
				throw std::runtime_error(localization::c_str(localization::entry::steam_err_check_running));
			}
			PROCESSENTRY32W process{};
			process.dwSize = sizeof(process);
			bool found = false;
			for (auto next = Process32FirstW(snapshot, &process); next; next = Process32NextW(snapshot, &process))
			{
				if (_wcsicmp(process.szExeFile, L"steam.exe") == 0)
				{
					const auto handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.th32ProcessID);
					std::array<wchar_t, 32768> filename{};
					DWORD length = static_cast<DWORD>(filename.size());
					const auto known_path = handle && QueryFullProcessImageNameW(handle, 0, filename.data(), &length);
					if (handle)
					{
						CloseHandle(handle);
					}
					if (!known_path || _wcsicmp(std::filesystem::path(filename.data()).lexically_normal().c_str(),
						(root / "steam.exe").lexically_normal().c_str()) == 0)
					{
						found = true;
						break;
					}
				}
			}
			CloseHandle(snapshot);
			return found;
		}

		std::string read_shortcuts(const std::filesystem::path& path)
		{
			if (!std::filesystem::exists(path))
			{
				return {};
			}
			std::ifstream file(path, std::ios::binary);
			if (!file || std::filesystem::file_size(path) > 16 * 1024 * 1024)
			{
				throw std::runtime_error(localization::c_str(localization::entry::steam_err_read_vdf));
			}
			std::string data(std::istreambuf_iterator<char>(file), {});
			if (file.bad() || data.empty())
			{
				bad_vdf();
			}
			return data;
		}

		std::string_view shortcut_batch(key& entry)
		{
			const auto* options = entry.find("LaunchOptions");
			if (!options || options->type != 1)
			{
				return {};
			}
			const std::string_view args(options->bytes.c_str());
			constexpr std::string_view prefix = R"cmd(/d /c ".\)cmd";
			const auto start = args.rfind(prefix);
			// Windows has no prefix. Proton adds STEAM_COMPAT_DATA_PATH and %command%.
			if (start == std::string_view::npos || !args.ends_with('"')
				|| (start != 0 && (!args.starts_with("STEAM_COMPAT_DATA_PATH=")
					|| !args.substr(0, start).ends_with(" %command% "))))
			{
				return {};
			}
			return args.substr(start + prefix.size(), args.size() - start - prefix.size() - 1);
		}

		void update(std::vector<key>& entries, const shortcut& desired, const shortcut_command& command)
		{
			const auto matches = [&](key& entry) { return shortcut_batch(entry) == desired.batch; };
			auto match = std::ranges::find_if(entries, matches);
			if (match == entries.end())
			{
				// Steam reserves IDs with the high bit set for non-Steam games.
				auto id = crc32::from_data(desired.batch.data(), desired.batch.size()) | 0x80000000u;
				std::string id_bytes;
				do
				{
					id_bytes.assign(reinterpret_cast<const char*>(&id), sizeof(id));
					id = (id + 1) | 0x80000000u;
				} while (std::ranges::any_of(entries, [&](key& entry)
				{
					const auto* appid = entry.find("appid");
					return appid && appid->bytes == id_bytes;
				}));
				entries.emplace_back();
				match = std::prev(entries.end());
				match->set("appid", 2, id_bytes);
				match->set_string("icon", "");
				match->set_string("ShortcutPath", "");
				match->set("AllowOverlay", 2, std::string("\x01\0\0\0", 4));
				match->set("AllowDesktopConfig", 2, std::string("\x01\0\0\0", 4));
				match->children.push_back({ 0, "tags", {}, {} });
			}
			match->set_string("AppName", desired.name);
			match->set_string("Exe", "\"" + command.executable + "\"");
			match->set_string("StartDir", "\"" + command.directory + "\"");
			match->set_string("LaunchOptions", command.prefix + desired.cmd_options());
			entries.erase(std::remove_if(std::next(match), entries.end(), matches), entries.end());
		}

		void reconcile(std::vector<key>& entries, const std::vector<shortcut>& shortcuts,
			const shortcut_command& command, const std::function<bool(std::string_view)>& is_managed_batch)
		{
			// Allocate IDs while the old entries still reserve theirs.
			for (const auto& desired : shortcuts)
			{
				update(entries, desired, command);
			}
			std::erase_if(entries, [&](key& entry)
			{
				const auto batch = shortcut_batch(entry);
				return is_managed_batch(batch) && std::ranges::find(shortcuts, batch, &shortcut::batch) == shortcuts.end();
			});
		}
	}

	bool under_wine()
	{
		static const auto detected = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
		return detected;
	}

	std::filesystem::path wine_home()
	{
		auto home = environment(L"WINEHOMEDIR");
		// Wine supplies an NT path such as \??\Z:\home\user. Win32 uses the \\?\ prefix.
		if (home.starts_with("\\??\\"))
		{
			home[1] = '\\';
		}

		std::error_code error;
		auto path = io::path_from_utf8(home);
		if (path.is_absolute() && std::filesystem::is_directory(path, error))
		{
			return path;
		}

		home = environment(L"HOME");
		path = home.starts_with('/') ? from_unix_path(home) : std::filesystem::path{};
		return !path.empty() && std::filesystem::is_directory(path, error) ? path : std::filesystem::path{};
	}

	std::filesystem::path shortcut_root()
	{
		if (!under_wine())
		{
			std::array<wchar_t, MAX_PATH> path{};
			DWORD size = sizeof(path);
			if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath",
				RRF_RT_REG_SZ, nullptr, path.data(), &size) == ERROR_SUCCESS && path.front())
			{
				return path.data();
			}
			return get_install_path();
		}

		const auto steam = from_unix_path(environment(L"STEAM_COMPAT_CLIENT_INSTALL_PATH"));
		if (!steam.empty() && std::filesystem::is_directory(steam / "config"))
		{
			return steam;
		}
		// Launchers such as Heroic leave the variable above empty, and Wine doesn't pass HOME on.
		const auto home = wine_home();
		if (!home.empty())
		{
			for (const auto suffix : { ".steam/root", ".local/share/Steam",
				".var/app/com.valvesoftware.Steam/.local/share/Steam",
				".var/app/com.valvesoftware.Steam/data/Steam" })
			{
				// The home can be a \\?\ path, where only backslashes separate folders.
				const auto candidate = (home / suffix).make_preferred();
				std::error_code error;
				if (std::filesystem::is_directory(candidate / "config", error))
				{
					return candidate;
				}
			}
		}
		return {};
	}

	bool is_client_running(const std::filesystem::path& root)
	{
		return is_running(root);
	}

	void sync_shortcuts(const std::filesystem::path& directory, const std::vector<shortcut>& shortcuts,
		const std::function<bool(std::string_view)>& is_managed_batch)
	{
		const auto root = shortcut_root();
		if (root.empty())
		{
			if (shortcuts.empty())
			{
				return;
			}
			throw std::runtime_error(localization::c_str(localization::entry::steam_err_not_found));
		}
		const auto path = profile(root, !shortcuts.empty());
		if (path.empty())
		{
			return;
		}
		const auto original = read_shortcuts(path);
		std::vector<key> tree{ { 0, "shortcuts", {}, {} } };
		if (!original.empty())
		{
			std::string_view input(original);
			tree = read_keys(input);
			if (!input.empty() || tree.size() != 1 || tree.front().type != 0 || tree.front().name != "shortcuts")
			{
				bad_vdf();
			}
		}

		const auto command = shortcuts.empty() ? shortcut_command{} : command_for(directory);
		auto& entries = tree.front().children;
		reconcile(entries, shortcuts, command, is_managed_batch);
		if (entries.empty() && original.empty())
		{
			return;
		}
		std::string data;
		write_keys(tree, data);
		if (data == original)
		{
			return;
		}
		if (is_running(root))
		{
			throw client_running();
		}
		for (size_t i = 0; i < entries.size(); ++i)
		{
			entries[i].name = std::to_string(i);
		}
		data.clear();
		write_keys(tree, data);

		std::filesystem::create_directories(path.parent_path());
		auto temp = path;
		temp += std::format(".competitive-pluto-{}.tmp", GetCurrentProcessId());
		const auto replace = [&]
		{
			std::ofstream file(temp, std::ios::binary | std::ios::trunc);
			file.write(data.data(), static_cast<std::streamsize>(data.size()));
			file.close();
			if (is_running(root))
			{
				throw client_running();
			}
			return file.good() && read_shortcuts(path) == original
				&& MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
		};
		try
		{
			if (replace())
			{
				return;
			}
			throw std::runtime_error(localization::c_str(localization::entry::steam_err_update_failed));
		}
		catch (...)
		{
			std::error_code error;
			std::filesystem::remove(temp, error);
			throw;
		}
	}
}
