#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "updater.hpp"
#include "tools.hpp"
#include "steam_shortcuts.hpp"

#include "ui/game_page.hpp"
#include "ui/overlay.hpp"

#include <utils/http.hpp>
#include <utils/steam.hpp>
#include <utils/string.hpp>
#include <utils/plutonium.hpp>

#define ORIGINAL_BOOTSTRAPPER_NAME "plutonium-bootstrapper-win32.exe"

namespace bootstrapper
{
	namespace
	{
		std::filesystem::path get_bin_path()
		{
			return utils::plutonium::get_appdata_path() / "bin";
		}

		void rename_bin(const std::string& new_name)
		{
			const auto path = get_bin_path() / ORIGINAL_BOOTSTRAPPER_NAME;
			const auto new_path = get_bin_path() / new_name;

			if (std::filesystem::exists(path))
			{
				printf("bootstrapper: renaming \"%s\" -> \"%s\"\n",
					path.generic_string().c_str(), new_path.generic_string().c_str());
				std::filesystem::rename(path, new_path);
			}
			else
			{
				printf("bootstrapper: cannot rename, \"%s\" does not exist\n", path.generic_string().c_str());
			}
		}

		bool launch(const std::filesystem::path& bootstrapper_path, const config::game_settings& settings,
			const std::string& binary_name, const std::string& username)
		{
			const auto working_dir = utils::plutonium::get_appdata_path();
			const auto working_dir_str = working_dir.generic_string();

			const auto& install_path = settings.install_path;

			auto launch_cmd = std::format(
				"\"{}\" {} \"{}\" -lan +name \"{}\" {} {}",
				bootstrapper_path.generic_string(),
				binary_name,
				install_path,
				username,
				"+set cg_flashScriptHashes 1 +set cg_drawIdentifier 1",
				settings.additional_args
			);

			printf("Command: %s\n", launch_cmd.c_str());

			STARTUPINFO si{};
			PROCESS_INFORMATION pi{};
			si.cb = sizeof(si);

			if (!CreateProcessA(nullptr, launch_cmd.data(), nullptr, nullptr, false, NULL, nullptr,
				working_dir_str.c_str(),
				&si, &pi))
			{
				printf("Failed to start the game (error %lu)\n", GetLastError());
				return false;
			}

			CloseHandle(pi.hProcess);
			CloseHandle(pi.hThread);

			return true;
		}
	}

	void restore_name()
	{
		auto found = false;

		for (const auto& game : launcher::get()->get_supported_games())
		{
			const auto path = get_bin_path() / game->vanilla_binary_name;

			if (utils::io::file_exists(path))
			{
				const auto new_path = get_bin_path() / ORIGINAL_BOOTSTRAPPER_NAME;
				printf("bootstrapper: restoring \"%s\" -> \"%s\"\n",
					path.generic_string().c_str(), new_path.generic_string().c_str());
				std::filesystem::rename(path, new_path);
				found = true;
				break;
			}
		}

		if (!found)
		{
			printf("bootstrapper: no renamed bootstrapper found, nothing to restore\n");
		}
	}

	void run()
	{
		const auto game = launcher::get()->current_game_;
		if (!game)
		{
			return;
		}

		// attempt to get steam folder
		auto& game_settings = config::get_game_settings(game->id);

		if (game_settings.install_path.empty())
		{
			for (const auto& library : utils::steam::get_library_paths())
			{
				const auto steam_path =
					library / "steamapps" / "common" / game->steam_folder_name;

				printf("Steam folder: %s\n", steam_path.generic_string().c_str());

				if (utils::io::directory_exists(steam_path))
				{
					game_settings.install_path = steam_path.generic_string();
					config::save();
					if (game_settings.steam_shortcut)
					{
						steam_shortcuts::sync();
					}
					break;
				}
			}
		}

		// all intentional copies
		const auto game_id = game->id;
		const auto name = game->name;
		const auto color = game->color;
		const auto binary_name = game->binary_name;
		const auto vanilla_binary_name = game->vanilla_binary_name;
		const auto username = config::info.username;
		const auto online = launcher::get()->online_;
		const auto settings = config::get_game_settings(game->id);

		overlay::run_task("LAUNCHING", [=](const overlay::progress& progress)
			{
				try
				{
#ifndef DEBUG
					if (online)
					{
						printf("bootstrapper: online, running plutonium updater\n");
						restore_name(); // updater will need to know the original name
						updater::pluto::run(progress);

						// the launcher is closing
						if (progress.cancelled())
						{
							printf("bootstrapper: cancelled after plutonium updater\n");
							return;
						}

						if (config::info.auto_patch_updates)
						{
							tools::check_tools_for_updates(game_id, progress);
						}
						else
						{
							printf("bootstrapper: auto_patch_updates is off, skipping tool updates\n");
						}

						if (progress.cancelled())
						{
							printf("bootstrapper: cancelled after tool updates\n");
							return;
						}
					}
					else
					{
						printf("bootstrapper: launcher is OFFLINE, skipping plutonium + tool updates\n");
					}
#else
					printf("bootstrapper: DEBUG build, skipping plutonium + tool updates\n");
#endif

					progress(std::format("Starting {}...", name), -1.0f);

					if (settings.compatibility_mode)
					{
						rename_bin(vanilla_binary_name);
					}

					const auto bin_dir = get_bin_path();
					const auto bootstrapper_path = bin_dir / (settings.compatibility_mode
						? vanilla_binary_name
						: ORIGINAL_BOOTSTRAPPER_NAME);

					if (!launch(bootstrapper_path, settings, binary_name, username))
					{
						progress("Could not start the game", 0.0f);
						progress.wait(10.0f);
						return;
					}

					progress.wait(3.0f); // linger after launch

					if (config::info.close_on_launch)
					{
						config::save();
						std::exit(0);
					}
				}
				catch (const std::exception& e)
				{
					if (progress.cancelled())
					{
						printf("bootstrapper: exception after cancel (ignored): %s\n", e.what());
						return;
					}

					printf("Launch failed: %s\n", e.what());
					progress(std::format("Launch failed: {}", e.what()), 0.0f);
					progress.wait(10.0f);
				}
			},
			{ .accent = color });
	}
}
