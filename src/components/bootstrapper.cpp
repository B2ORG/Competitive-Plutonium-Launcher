#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "dxvk.hpp"
#include "updater.hpp"
#include "tools.hpp"
#include "window.hpp"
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
			return utils::plutonium::get_install_path() / "bin";
		}

		bool has_content(const std::filesystem::path& path)
		{
			std::error_code error;
			const auto size = std::filesystem::file_size(path, error);
			return !error && size > 0;
		}

		void rename_bin(const std::string& new_name)
		{
			const auto path = get_bin_path() / ORIGINAL_BOOTSTRAPPER_NAME;
			const auto new_path = get_bin_path() / new_name;

			if (std::filesystem::exists(path))
			{
				printf("bootstrapper: renaming \"%ls\" -> \"%ls\"\n",
					path.c_str(), new_path.c_str());
				std::filesystem::rename(path, new_path);
			}
			else
			{
				printf("bootstrapper: cannot rename, \"%ls\" does not exist\n", path.c_str());
			}
		}

		std::wstring widen_launch_args(const std::string& args)
		{
			// Preserve the code page used by CreateProcessA for existing game settings.
			const auto size = static_cast<int>(args.size());
			std::wstring wide(MultiByteToWideChar(CP_ACP, 0, args.data(), size, nullptr, 0), L'\0');
			if (!wide.empty())
			{
				MultiByteToWideChar(CP_ACP, 0, args.data(), size, wide.data(), static_cast<int>(wide.size()));
			}
			return wide;
		}

		bool launch(const std::filesystem::path& bootstrapper_path, const config::game_settings& settings,
			const std::string& binary_name, const std::string& username)
		{
			const auto working_dir = utils::plutonium::get_install_path();

			const auto args = std::format(
				"{} \"{}\" -lan +name \"{}\" +set cg_flashScriptHashes 1 +set cg_drawIdentifier 1 {}",
				binary_name,
				settings.install_path,
				username,
				settings.additional_args
			);
			auto launch_cmd = std::format(L"\"{}\" {}", bootstrapper_path.native(), widen_launch_args(args));

			printf("Command: %ls\n", launch_cmd.c_str());

			STARTUPINFOW si{};
			PROCESS_INFORMATION pi{};
			si.cb = sizeof(si);

			if (!CreateProcessW(bootstrapper_path.c_str(), launch_cmd.data(), nullptr, nullptr, false, NULL, nullptr,
				working_dir.c_str(),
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
		const auto new_path = get_bin_path() / ORIGINAL_BOOTSTRAPPER_NAME;
		if (std::filesystem::exists(new_path))
		{
			return;
		}

		auto found = false;

		for (const auto& game : launcher::get()->get_supported_games())
		{
			const auto path = get_bin_path() / game->vanilla_binary_name;

			if (utils::io::file_exists(path))
			{
				printf("bootstrapper: restoring \"%ls\" -> \"%ls\"\n",
					path.c_str(), new_path.c_str());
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

	bool can_launch(const launcher::game& game)
	{
		if (updater::pluto::updating() || updater::pluto::needs_recovery()
			|| utils::plutonium::install_path_error())
		{
			return false;
		}
		if (!updater::pluto::failed())
		{
			return true;
		}

		const auto base = utils::plutonium::get_install_path();
		if (!has_content(base / "games" / (game.binary_name + ".exe")))
		{
			return false;
		}

		const auto bin = base / "bin";
		return has_content(bin / ORIGINAL_BOOTSTRAPPER_NAME)
			|| std::ranges::any_of(launcher::get()->get_supported_games(), [&](const auto* supported)
		{
			return has_content(bin / supported->vanilla_binary_name);
		});
	}

	void run()
	{
		const auto game = launcher::get()->current_game_;
		if (!game || overlay::busy() || !can_launch(*game))
		{
			return;
		}

		// attempt to get steam folder
		auto& game_settings = config::get_game_settings(game->id);
		const auto had_game_folder = !game_settings.install_path.empty();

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
		const auto name = game->name;
		const auto color = game->color;
		const auto binary_name = game->binary_name;
		const auto vanilla_binary_name = game->vanilla_binary_name;
		const auto username = config::info.username;
		const auto close_on_launch = config::info.close_on_launch;
		const auto game_id = game->id;
		const auto online = launcher::get()->online_;
		const auto auto_patch_updates = config::info.auto_patch_updates;
		const auto settings = config::get_game_settings(game->id);

		// DXVK is applied when settings change and on launcher start. The only gap is
		// a game folder that was detected just now, so install it before this launch.
		const auto sync_dxvk = !had_game_folder && !settings.install_path.empty() && !settings.dxvk_branch.empty();

		overlay::run_task("LAUNCHING", [=](const overlay::progress& progress)
		{
			try
			{
				utils::plutonium::require_install_path();

				if (online)
				{
					if (auto_patch_updates)
					{
						tools::check_tools_for_updates(game_id, progress);
					}
					else
					{
						printf("bootstrapper: auto_patch_updates is off, skipping tool updates\n");
					}
				}
				else
				{
					printf("bootstrapper: launcher is OFFLINE, skipping tool updates\n");
				}

				const auto dxvk_warning = sync_dxvk ? dxvk::sync(settings, online, progress) : std::string{};
				if (!dxvk_warning.empty() && (!progress(dxvk_warning, -1.0f) || !progress.wait(5.0f)))
				{
					return;
				}

				if (!progress(std::format("Starting {}...", name), -1.0f))
				{
					return;
				}

				utils::plutonium::require_install_path();
				restore_name();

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

				if (progress.wait(3.0f) && close_on_launch)
				{
					window::close();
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
