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
			const auto new_path = get_bin_path() / launcher::get()->current_game_->vanilla_binary_name;

			if (std::filesystem::exists(path))
			{
				std::filesystem::rename(path, new_path);
			}
		}

		void launch(const std::filesystem::path& bootstrapper_path,
			const config::game_settings& settings)
		{
			const auto working_dir = utils::plutonium::get_appdata_path();
			const auto working_dir_str = working_dir.generic_string();

			const auto& install_path = settings.install_path;
			const auto& binary_name = launcher::get()->current_game_->binary_name;
			const auto& username = config::info.username;

			auto launch_cmd = std::format(
				"\"{}\" {} \"{}\" -lan +name \"{}\" {}",
				bootstrapper_path.generic_string(),
				binary_name,
				install_path,
				username,
				settings.additional_args
			);

			printf("Command: %s\n", launch_cmd.c_str());

			STARTUPINFO si{};
			PROCESS_INFORMATION pi{};
			si.cb = sizeof(si);

			CreateProcessA(nullptr, launch_cmd.data(), nullptr, nullptr, false, NULL, nullptr,
				working_dir_str.c_str(),
				&si, &pi);

			CloseHandle(pi.hProcess);
			CloseHandle(pi.hThread);
		}
	}

	void restore_name()
	{
		for (const auto& game : launcher::get()->get_supported_games())
		{
			const auto path = get_bin_path() / game->vanilla_binary_name;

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
		if (launcher::get()->online_)
		{
			restore_name(); // updater will need to know the original name
			updater::pluto::run();
		}

		const auto& game_info = config::get_game_settings(launcher::get()->current_game_->slug);
		auto bootstrapper_renamed = false;

		if (game_info.compatibility_mode)
		{
			rename_bin();
			bootstrapper_renamed = true;
		}

		const auto bin_dir = utils::plutonium::get_appdata_path() / "bin";
		const auto bootstrapper_path = bin_dir / (bootstrapper_renamed
			? launcher::get()->current_game_->vanilla_binary_name
			: "plutonium-bootstrapper-win32.exe");

		launch(bootstrapper_path, game_info);
	}
}
