#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "dxvk.hpp"
#include "localization.hpp"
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

		std::wstring quote_argument(const std::wstring_view value)
		{
			std::wstring result = L"\"";
			size_t backslashes = 0;
			for (const auto ch : value)
			{
				if (ch == L'\\')
				{
					++backslashes;
					continue;
				}
				result.append(ch == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
				backslashes = 0;
				result += ch;
			}
			result.append(2 * backslashes, L'\\');
			return result + L'"';
		}

		// The same command line for PLAY and for Steam shortcuts
		std::wstring build_launch_args(const std::string& binary_name, const config::game_settings& settings,
			const std::string& username)
		{
			return std::format(
				L"{} {} -lan +name {} +set cg_flashScriptHashes 1 +set cg_drawIdentifier 1 {}",
				utils::string::from_utf8(binary_name), quote_argument(utils::string::from_utf8(settings.install_path)),
				quote_argument(utils::string::from_utf8(username)), utils::string::from_utf8(settings.additional_args));
		}

		HANDLE launch(const std::string& vanilla_binary_name, const bool compatibility_mode, const std::wstring& args)
		{
			utils::plutonium::require_install_path();
#ifdef CPL_MANIFEST_TOOLS
			const auto launch_lock = utils::plutonium::lock_game_files();
			const auto base = utils::plutonium::get_install_path();
			if (utils::plutonium::recovery_pending(base))
				throw std::runtime_error(localization::c_str(localization::entry::patches_recovery));
			if (!utils::plutonium::game_running(base))
#endif
			{
				restore_name();
				if (compatibility_mode)
				{
					rename_bin(vanilla_binary_name);
				}
			}

			const auto working_dir = utils::plutonium::get_install_path();
			const auto bootstrapper_path = working_dir / "bin" / (compatibility_mode
				? vanilla_binary_name : ORIGINAL_BOOTSTRAPPER_NAME);
			auto launch_cmd = std::format(L"\"{}\" {}", bootstrapper_path.native(), args);

			printf("Command: %ls\n", launch_cmd.c_str());

			STARTUPINFOW si{};
			PROCESS_INFORMATION pi{};
			si.cb = sizeof(si);

			if (!CreateProcessW(bootstrapper_path.c_str(), launch_cmd.data(), nullptr, nullptr, false, NULL, nullptr,
				working_dir.c_str(), &si, &pi))
			{
				printf("Failed to start the game (error %lu)\n", GetLastError());
				return nullptr;
			}

			CloseHandle(pi.hThread);
			return pi.hProcess;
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

	bool has_game(const std::filesystem::path& install_path, const launcher::game& game)
	{
		return has_content(install_path / "games" / (game.binary_name + ".exe"));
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
		return has_game(base, game) && has_client(base);
	}

	bool has_client(const std::filesystem::path& install_path)
	{
		const auto bin = install_path / "bin";
		return has_content(bin / ORIGINAL_BOOTSTRAPPER_NAME)
			|| std::ranges::any_of(launcher::get()->get_supported_games(), [&](const auto* supported)
		{
			return has_content(bin / supported->vanilla_binary_name);
		});
	}

	std::filesystem::path find_game_folder(const launcher::game& game)
	{
		for (const auto& library : utils::steam::get_library_paths())
		{
			const auto steam_path = library / "steamapps" / "common" / game.steam_folder_name;
			printf("Steam folder: %ls\n", steam_path.c_str());
			if (utils::io::directory_exists(steam_path))
			{
				return steam_path;
			}
		}
		return {};
	}

	int run_shortcut(const launcher::game& game, const config::game_settings& settings)
	{
		const auto args = build_launch_args(game.binary_name, settings, config::info.username);
		const auto process = launch(game.vanilla_binary_name, settings.compatibility_mode, args);
		if (!process)
		{
			throw std::runtime_error(localization::c_str(localization::entry::bootstrapper_err_could_not_start));
		}

		// Keep the Steam shortcut's process chain alive for as long as the game runs.
		DWORD result = 1;
		WaitForSingleObject(process, INFINITE);
		GetExitCodeProcess(process, &result);
		CloseHandle(process);
		return static_cast<int>(result);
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
		if (game_settings.install_path.empty())
		{
			game_settings.install_path = utils::io::path_to_utf8(find_game_folder(*game), true);
			if (!game_settings.install_path.empty())
			{
				if (!config::save())
				{
					// still launches with the detected folder, the next PLAY detects it again
					printf("bootstrapper: could not save the detected game folder\n");
				}
				else if (game_settings.steam_shortcut)
				{
					steam_shortcuts::sync();
				}
			}
		}

		// all intentional copies
		const auto name = game->name;
		const auto color = game->color;
		const auto binary_name = game->binary_name;
		const auto vanilla_binary_name = game->vanilla_binary_name;
		const auto close_on_launch = config::info.close_on_launch;
		const auto game_id = game->id;
#ifdef CPL_MANIFEST_TOOLS
		const auto online = launcher::get()->online_ && !updater::pluto::failed();
#else
		const auto online = launcher::get()->online_;
#endif
		const auto settings = config::get_game_settings(game->id);
		const auto profile_settings = config::info;

		overlay::run_task(localization::c_str(localization::entry::bootstrapper_task_launching), [=](const overlay::progress& progress)
		{
			try
			{
				utils::plutonium::require_install_path();

				// Profiles can share a game folder with different DXVK choices (a Steam shortcut may have
				// started another profile), so put this profile's choice in place. Updates are checked
				// on launcher start and when settings change.
				const auto dxvk_warning = dxvk::sync(settings, online, progress, false);
#ifdef CPL_MANIFEST_TOOLS
				const bool show_warning = online && !dxvk_warning.empty();
#else
				const bool show_warning = !dxvk_warning.empty();
#endif
				if (show_warning && (!progress(dxvk_warning, -1.0f) || !progress.wait(5.0f)))
				{
					return;
				}

#ifdef CPL_MANIFEST_TOOLS
				if (!tools::prepare_launch(profile_settings, progress, game_id) && !progress.cancelled())
				{
					if (!progress.confirm_quarantine()) return;
				}
#else
				tools::reconcile(profile_settings, online, progress, profile_settings.auto_patch_updates ? game_id : std::string{});
#endif
				if (progress.cancelled())
				{
					return;
				}

				if (!progress(localization::format(localization::entry::bootstrapper_status_starting, name), -1.0f))
				{
					return;
				}

				const auto args = build_launch_args(binary_name, settings, profile_settings.username);
				const auto process = launch(vanilla_binary_name, settings.compatibility_mode, args);
				if (!process)
				{
					progress(localization::c_str(localization::entry::bootstrapper_err_could_not_start), 0.0f);
					progress.wait(10.0f);
					return;
				}
				CloseHandle(process);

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
				progress(localization::format(localization::entry::bootstrapper_err_launch_failed, e.what()), 0.0f);
				progress.wait(10.0f);
			}
		},
		{ .accent = color });
	}
}
