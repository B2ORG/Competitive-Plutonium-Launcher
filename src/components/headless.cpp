#include <std_include.hpp>

#include "headless.hpp"
#include "bootstrapper.hpp"
#include "dxvk.hpp"
#include "profiles.hpp"
#include "steam_shortcuts.hpp"
#include "tools.hpp"
#include "updater.hpp"

#include "ui/overlay.hpp"

#include <utils/http.hpp>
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
			return std::format("The Plutonium install folder \"{}\" can't be used. {} Open the launcher to change it.",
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
			throw std::runtime_error("Usage: --headless [<game> [--profile <positive numeric ID>]]");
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

			if (config::info.show_debug_console && has_console())
			{
				FILE* f;
				freopen_s(&f, "CONOUT$", "w", stdout);
				freopen_s(&f, "CONOUT$", "w", stderr);
			}
			overlay::set_listener(print_status);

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
					return fail("This Steam shortcut uses an old install folder. Open the launcher to refresh it.");
				}
			}

			// a self update replaced this exe, so the link has to follow the new file
			steam_shortcuts::refresh_launcher_link();

			auto* const game = find_game(args.game);
			if (!args.game.empty() && !game)
			{
				return fail(std::format("Unknown game \"{}\".", args.game));
			}

			if (args.profile)
			{
				auto& settings = config::get_game_settings(game->id);
				if (settings.install_path.empty())
				{
					const auto detected = utils::io::path_to_utf8(bootstrapper::find_game_folder(*game), true);
					if (detected.empty())
					{
						throw std::runtime_error(std::format("Set the {} game folder in profile {}.", game->name, *args.profile));
					}
					settings.install_path = profiles::save_detected_game_folder(*args.profile, game->id, detected);
				}
			}

			const overlay::progress progress(overlay::task_slot::foreground);
			message("Checking for updates...");

			l->online_ = utils::http::has_internet_connection();
			if (!l->online_)
			{
				message("No internet connection, skipping updates.");
			}

		#ifndef DEBUG
			if (l->online_)
			{
				try
				{
					// restarts headless when there's an update, and doesn't return
					updater::self::run(progress);
				}
				catch (const std::exception& e)
				{
					message(std::format("Could not update the launcher: {}", e.what()));
				}
			}
		#endif

			// also recovers an interrupted update when offline
			updater::pluto::start(true);

			if (const auto* error = utils::plutonium::install_path_error())
			{
				return fail(install_folder_problem(error));
			}

			if (updater::pluto::failed() && !bootstrapper::has_client(utils::plutonium::get_install_path()))
			{
				return fail(install_folder_problem(l->online_ ? "The Plutonium client could not be downloaded."
					: "Plutonium needs an internet connection to update."));
			}

			if (game && !bootstrapper::can_launch(*game))
			{
				return fail("Plutonium is not ready to start. Open the launcher to repair it.");
			}

			if (updater::pluto::failed())
			{
				message("Could not update Plutonium, continuing with the installed version.");
			}

			std::string warnings;
			if (game)
			{
				warnings = dxvk::sync(config::get_game_settings(game->id), l->online_, progress);
			}

			const auto tool_warnings = tools::reconcile(config::info, l->online_, progress,
				game && config::info.auto_patch_updates ? game->id : std::string{});
			if (!tool_warnings.empty())
			{
				warnings += (warnings.empty() ? "" : "\n") + tool_warnings;
			}
			if (!warnings.empty())
			{
				show_warnings(warnings);
			}

			if (game)
			{
				message(std::format("Starting {}...", game->name));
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
