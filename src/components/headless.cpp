#include <std_include.hpp>

#include "headless.hpp"
#include "bootstrapper.hpp"
#include "dxvk.hpp"
#include "localization.hpp"
#include "profiles.hpp"
#include "steam_shortcuts.hpp"
#include "tools.hpp"
#include "updater.hpp"

#include "ui/overlay.hpp"

#include <utils/http.hpp>
#include <utils/finally.hpp>
#include <utils/plutonium.hpp>
#include <utils/string.hpp>

#include <charconv>
#include <cstdlib>
#include <memory>
#include <optional>

namespace headless
{
	namespace
	{
		HANDLE output = INVALID_HANDLE_VALUE;
		std::string current_line, current_phase;

		// print to the console of the batch file that started us
		void attach_console()
		{
			if (!AttachConsole(ATTACH_PARENT_PROCESS) && GetLastError() != ERROR_ACCESS_DENIED)
			{
				output = GetStdHandle(STD_ERROR_HANDLE);
				return;
			}

			output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
				nullptr, OPEN_EXISTING, 0, nullptr);
		}

		void write(const std::string& text)
		{
			DWORD written;
			WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
		}

		void message(const std::string& text)
		{
			write(text + "\n");
			current_line.clear();
			current_phase.clear();
		}

		// stderr can be redirected to a file or a pipe without a console window to show it
		bool has_console()
		{
			DWORD mode;
			return output && output != INVALID_HANDLE_VALUE && GetConsoleMode(output, &mode);
		}

		// Warnings that don't stop the launch. A Steam start without a console shows them in one dialog.
		void show_warnings(const std::string& warnings)
		{
			message(warnings);
			if (!has_console())
			{
				MessageBoxW(nullptr, utils::string::from_utf8(warnings).c_str(), L"Competitive Plutonium Launcher",
					MB_OK | MB_ICONWARNING);
			}
		}

		std::string install_folder_problem(const char* error)
		{
			return localization::format(localization::entry::headless_err_install_folder_problem,
				utils::io::path_to_utf8(utils::plutonium::get_install_path()), error);
		}

		// Steam starts shortcuts without a console, so errors that stop the launch need a dialog there.
		int fail(const std::string& text)
		{
			message(text);
			if (has_console())
			{
				Sleep(5000);
			}
			else
			{
				MessageBoxW(nullptr, utils::string::from_utf8(text).c_str(), L"Competitive Plutonium Launcher",
					MB_OK | MB_ICONERROR);
			}
			return 1;
		}

		// "Downloading Plutonium files (2/5) 40%" gets redrawn on its line until the phase changes
		void print_status(const std::string& status, const float fraction)
		{
			auto line = status;
			if (fraction >= 0.0f)
			{
				line += std::format(" {}%", static_cast<int>(std::clamp(fraction, 0.0f, 1.0f) * 100.0f));
			}

			if (line == current_line)
			{
				return;
			}

			const auto phase = status.substr(0, status.find(" ("));
			const auto length = line.size();

			CONSOLE_SCREEN_BUFFER_INFO info;
			if (phase == current_phase && GetConsoleScreenBufferInfo(output, &info) && info.dwCursorPosition.Y > 0)
			{
				SetConsoleCursorPosition(output, { 0, static_cast<SHORT>(info.dwCursorPosition.Y - 1) });
				line.resize(std::max(length, current_line.size()), ' ');
			}

			write(line + "\n");
			line.resize(length);
			current_line = std::move(line);
			current_phase = phase;
		}

		launcher::game* find_game(const std::string& id)
		{
			for (auto* game : launcher::get()->get_supported_games())
			{
				if (game->id == id)
				{
					return game;
				}
			}

			return nullptr;
		}

		struct arguments
		{
			std::string game;
			std::optional<unsigned int> profile;
		};

		arguments parse_arguments(const int argc, char* const argv[])
		{
			if (!argc)
			{
				return {};
			}
			const std::string_view game(argv[0]);
			if (!game.empty() && !game.starts_with('-'))
			{
				if (argc == 1)
				{
					return { std::string(game), std::nullopt };
				}
				if (argc == 3 && std::string_view(argv[1]) == "--profile")
				{
					const std::string_view value(argv[2]);
					unsigned int id = 0;
					const auto end = value.data() + value.size();
					const auto [ptr, error] = std::from_chars(value.data(), end, id);
					if (error == std::errc{} && ptr == end && id)
					{
						return { std::string(game), id };
					}
				}
			}
			throw std::runtime_error(localization::c_str(localization::entry::headless_err_usage));
		}

		int run_game(const arguments& args)
		{
			auto* l = launcher::get();
			l->headless_ = true;

			if (args.profile)
			{
				// Load the requested snapshot only. The GUI's active profile and live copy stay untouched.
				config::info = profiles::load_for_launch(*args.profile);
			}
			else if (!config::load())
			{
				config::save();
			}
			localization::set_language(config::info.language);

			if (config::info.show_debug_console && has_console())
			{
				FILE* f;
				freopen_s(&f, "CONOUT$", "w", stdout);
				freopen_s(&f, "CONOUT$", "w", stderr);
			}
			overlay::set_listener(print_status);
#ifdef CPL_MANIFEST_TOOLS
			const auto shutdown = utils::finally([] { overlay::shutdown(); });
#endif

			if (const auto* error = utils::plutonium::install_path_error())
			{
				return fail(install_folder_problem(error));
			}

			if (!args.profile)
			{
				// Legacy batches start the game themselves from a fixed folder after --headless returns.
				wchar_t* folder = nullptr;
				const auto read_error = _wdupenv_s(&folder, nullptr, L"CPL_SHORTCUT_INSTALL_FOLDER");
				const std::unique_ptr<wchar_t, decltype(&std::free)> shortcut_folder(folder, std::free);
				if (read_error || (shortcut_folder
					&& !utils::plutonium::same_install_path(shortcut_folder.get(), utils::plutonium::get_install_path())))
				{
					return fail(std::string(localization::get(localization::entry::headless_err_old_install_folder)));
				}
			}

			// a self update replaced this exe, so the link has to follow the new file
			steam_shortcuts::refresh_launcher_link();

			auto* const game = find_game(args.game);
			if (!args.game.empty() && !game)
			{
				return fail(localization::format(localization::entry::headless_err_unknown_game, args.game));
			}

			if (args.profile)
			{
				auto& settings = config::get_game_settings(game->id);
				if (settings.install_path.empty())
				{
					const auto detected = utils::io::path_to_utf8(bootstrapper::find_game_folder(*game), true);
					if (detected.empty())
					{
						throw std::runtime_error(localization::format(localization::entry::headless_err_set_game_folder,
							game->name, *args.profile));
					}
					settings.install_path = profiles::save_detected_game_folder(*args.profile, game->id, detected);
				}
			}

			const overlay::progress progress(overlay::task_slot::foreground);
			message(std::string(localization::get(localization::entry::headless_status_checking_updates)));

#ifdef CPL_MANIFEST_TOOLS
			l->current_game_ = game;
			l->online_ = true;
			if (game) l->begin_startup_checks();
#else
			l->online_ = utils::http::has_internet_connection();
			if (!l->online_)
			{
				message(std::string(localization::get(localization::entry::headless_status_no_internet)));
			}
#endif

		#ifndef DEBUG
			if (l->online_)
			{
				try
				{
#ifdef CPL_MANIFEST_TOOLS
					updater::self::start_check();
#else
					// restarts headless when there's an update, and doesn't return
					updater::self::run(progress);
#endif
				}
				catch (const std::exception& e)
				{
					message(localization::format(localization::entry::headless_err_update_launcher, e.what()));
				}
			}
		#endif

#ifdef CPL_MANIFEST_TOOLS
			if (game && l->online_) tools::warm_shortcut(config::info, game->id);
#endif
			// also recovers an interrupted update when offline
			updater::pluto::start(true);
#ifdef CPL_MANIFEST_TOOLS
			while (game && l->checking_updates() && (overlay::busy(overlay::task_slot::patches)
				|| overlay::busy(overlay::task_slot::launcher_check)))
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
#endif
#if defined(CPL_MANIFEST_TOOLS) && !defined(DEBUG)
			try
			{
				updater::self::finish_check();
			}
			catch (const std::exception& e)
			{
				message(localization::format(localization::entry::headless_err_update_launcher, e.what()));
			}
#endif

			if (const auto* error = utils::plutonium::install_path_error())
			{
				return fail(install_folder_problem(error));
			}

			if (updater::pluto::failed() && !bootstrapper::has_client(utils::plutonium::get_install_path()))
			{
				return fail(install_folder_problem(localization::c_str(l->online_
					? localization::entry::headless_err_client_download_failed
					: localization::entry::headless_err_needs_internet)));
			}

			if (game && !bootstrapper::can_launch(*game))
			{
				return fail(std::string(localization::get(localization::entry::headless_err_not_ready)));
			}

			if (updater::pluto::failed())
			{
				message(std::string(localization::get(localization::entry::headless_warn_update_pluto_failed)));
			}

			std::string warnings;
			if (game)
			{
#ifdef CPL_MANIFEST_TOOLS
				if (updater::pluto::failed())
				{
					dxvk::sync(config::get_game_settings(game->id), false, progress);
				}
				else
#endif
				{
					warnings = dxvk::sync(config::get_game_settings(game->id), l->online_, progress);
				}
			}

#ifdef CPL_MANIFEST_TOOLS
			if (!tools::prepare_launch(config::info, progress, game ? game->id : std::string{}))
			{
				warnings += (warnings.empty() ? std::string{} : "\n") + localization::c_str(localization::entry::patches_quarantine_incomplete);
			}
#else
			const auto tool_warnings = tools::reconcile(config::info, l->online_, progress,
				game && config::info.auto_patch_updates ? game->id : std::string{});
			if (!tool_warnings.empty())
			{
				warnings += (warnings.empty() ? "" : "\n") + tool_warnings;
			}
#endif
			if (!warnings.empty())
			{
				show_warnings(warnings);
			}

			if (game)
			{
				message(localization::format(localization::entry::headless_status_starting, game->name));
				if (args.profile)
				{
					return bootstrapper::run_shortcut(*game, config::get_game_settings(game->id));
				}
			}

			return 0;
		}
	}

	int run(const int argc, char* const argv[])
	{
		attach_console();
		try
		{
			return run_game(parse_arguments(argc, argv));
		}
		catch (const std::exception& e)
		{
			return fail(e.what());
		}
	}
}
