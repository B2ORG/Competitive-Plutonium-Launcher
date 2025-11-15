#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "config.hpp"
#include "utils/plutonium.hpp"

namespace components::bootstrapper
{
	void restore_name()
	{
		const auto working_dir = utils::plutonium::get_appdata_path() / "bin";
		const auto path = working_dir / "BlackOps.exe";
		const auto new_path = working_dir / "plutonium-bootstrapper-win32.exe";

		if (std::filesystem::exists(path))
		{
			std::filesystem::rename(path, new_path);
		}
	}

	void rename()
	{
		const auto working_dir = utils::plutonium::get_appdata_path() / "bin";
		const auto path = working_dir / "plutonium-bootstrapper-win32.exe";
		const auto new_path = working_dir / "BlackOps.exe";

		if (std::filesystem::exists(path))
		{
			std::filesystem::rename(path, new_path);
		}
	}

	void run()
	{
		const auto working_dir = utils::plutonium::get_appdata_path();
		const auto config_path = working_dir / "compatibility-config.json";
		const auto bootstrapper_path = working_dir / "bin" / "BlackOps.exe";

		components::config::runner_info info =
			components::config::read_config(config_path.string());

		// build the command
		std::wstring cmd_w =
			L"\"" + bootstrapper_path.wstring() + L"\" t5sp \"" +
			std::wstring(info.game_folder.begin(), info.game_folder.end()) +
			L"\" -lan +name \"" +
			std::wstring(info.username.begin(), info.username.end()) + L"\"";

		// extra args
		for (const auto& arg : info.extra_args)
		{
			cmd_w += L" " + std::wstring(arg.begin(), arg.end());
		}

		std::vector<wchar_t> cmd_buf(cmd_w.begin(), cmd_w.end());
		cmd_buf.push_back(L'\0');

		// launch pluto bootstrapper
		STARTUPINFOW si{};
		PROCESS_INFORMATION pi{};
		si.cb = sizeof(si);

		std::wstring working_dir_w(working_dir.wstring());
		if (!CreateProcessW(
			nullptr,
			cmd_buf.data(),
			nullptr,
			nullptr,
			FALSE,
			0,
			nullptr,
			working_dir_w.c_str(),
			&si,
			&pi))
		{
			throw std::runtime_error("failed to launch renamed bootstrapper");
		}

		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
	}
}
