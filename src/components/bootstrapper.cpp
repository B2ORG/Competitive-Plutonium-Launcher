#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "updater.hpp"

#include "ui/game_page.hpp"

#include <utils/plutonium.hpp>
#include <utils/string.hpp>
#include <utils/http.hpp>

#define ORIGINAL_NAME "plutonium-bootstrapper-win32.exe"

namespace bootstrapper
{
	namespace
	{
		std::filesystem::path get_bin_path()
		{
			return utils::plutonium::get_appdata_path() / "bin";
		}

		void rename_bin()
		{
			const auto path = get_bin_path() / ORIGINAL_NAME;
			const auto new_path = get_bin_path() / game_page::current_game->vanilla_binary_name;

			if (std::filesystem::exists(path))
			{
				std::filesystem::rename(path, new_path);
			}
		}

		void launch(const std::filesystem::path& bootstrapper_path,
			const config::game_info& game_info)
		{
			const auto working_dir = utils::plutonium::get_appdata_path();
			const auto username = utils::string::convert(config::info.username);
			const auto install_path = utils::string::convert(game_info.install_path);
			const auto game_slug = utils::string::convert(game_page::current_game->pluto_id);

			const auto launch_cmd =
				L"\"" + bootstrapper_path.wstring() +
				L"\" " + game_slug + L" \"" + install_path + L"\"" +
				L" -lan +name \"" + username + L"\"";

			// TODO: add additional args

			printf("Command: %ws\n", launch_cmd.c_str());

			// null terminator needed else it complains
			std::vector<wchar_t> cmd_buf(launch_cmd.begin(), launch_cmd.end());
			cmd_buf.push_back(L'\0');

			STARTUPINFOW si{};
			PROCESS_INFORMATION pi{};
			si.cb = sizeof(si);

			if (!CreateProcessW(nullptr, cmd_buf.data(),
				nullptr, nullptr, FALSE, 0, nullptr,
				working_dir.c_str(), &si, &pi))
			{
				throw std::runtime_error("Failed to launch plutonium bootstrapper");
			}

			CloseHandle(pi.hProcess);
			CloseHandle(pi.hThread);
		}
	}

	void restore_name()
	{
		for (const auto& game : games::game_list)
		{
			const auto path = get_bin_path() / game.vanilla_binary_name;

			if (utils::io::file_exists(path))
			{
				const auto new_path = get_bin_path() / ORIGINAL_NAME;
				std::filesystem::rename(path, new_path);
				break;
			}
		}
	}

	void run()
	{
		if (utils::http::has_internet_connection())
		{
			restore_name(); // updater will need to know the original name
			updater::pluto::run();
		}

		const auto& game_info = config::get_game_info(game_page::current_game->slug);
		auto bootstrapper_renamed = false;

		if (game_info.compatibility_mode)
		{
			rename_bin();
			bootstrapper_renamed = true;
		}

		const auto bin_dir = utils::plutonium::get_appdata_path() / "bin";
		const auto bootstrapper_path = bin_dir / (bootstrapper_renamed
			? game_page::current_game->vanilla_binary_name
			: "plutonium-bootstrapper-win32.exe");

		launch(bootstrapper_path, game_info);
	}
}
