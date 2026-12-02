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

		std::wstring widen_launch_args(const std::string& args, const UINT code_page = CP_ACP)
		{
			const auto size = static_cast<int>(args.size());
			const auto flags = code_page == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
			std::wstring wide(MultiByteToWideChar(code_page, flags, args.data(), size, nullptr, 0), L'\0');
			if (!wide.empty())
			{
				MultiByteToWideChar(code_page, flags, args.data(), size, wide.data(), static_cast<int>(wide.size()));
			}
			else if (code_page == CP_UTF8 && !args.empty())
			{
				// Existing Windows library discovery can store paths in the system code page.
				return widen_launch_args(args);
			}
			return wide;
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

		HANDLE launch(const std::string& vanilla_binary_name, const bool compatibility_mode, const std::wstring& args)
		{
			utils::plutonium::require_install_path();
			restore_name();
			if (compatibility_mode)
			{
				rename_bin(vanilla_binary_name);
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
		const auto args = std::format(
			L"{} {} -lan +name {} +set cg_flashScriptHashes 1 +set cg_drawIdentifier 1 {}",
			widen_launch_args(game.binary_name), quote_argument(widen_launch_args(settings.install_path, CP_UTF8)),
			quote_argument(widen_launch_args(config::info.username, CP_UTF8)),
			widen_launch_args(settings.additional_args, CP_UTF8));
		const auto process = launch(game.vanilla_binary_name, settings.compatibility_mode, args);
		if (!process)
		{
			throw std::runtime_error("Could not start the game.");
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
		const auto had_game_folder = !game_settings.install_path.empty();

		if (game_settings.install_path.empty())
		{
			game_settings.install_path = find_game_folder(*game).generic_string();
			if (!game_settings.install_path.empty())
			{
				config::save();
				if (game_settings.steam_shortcut)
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

				const auto args = std::format(
					"{} \"{}\" -lan +name \"{}\" +set cg_flashScriptHashes 1 +set cg_drawIdentifier 1 {}",
					binary_name, settings.install_path, username, settings.additional_args);
				const auto process = launch(vanilla_binary_name, settings.compatibility_mode, widen_launch_args(args));
				if (!process)
				{
					progress("Could not start the game", 0.0f);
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
				progress(std::format("Launch failed: {}", e.what()), 0.0f);
				progress.wait(10.0f);
			}
		},
		{ .accent = color });
	}
}
