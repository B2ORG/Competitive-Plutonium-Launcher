#include <std_include.hpp>

#include "headless.hpp"
#include "bootstrapper.hpp"
#include "dxvk.hpp"
#include "steam_shortcuts.hpp"
#include "tools.hpp"
#include "updater.hpp"

#include "ui/overlay.hpp"

#include <utils/http.hpp>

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
				return;
			}

			output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
				nullptr, OPEN_EXISTING, 0, nullptr);

			if (config::info.show_debug_console)
			{
				FILE* f;
				freopen_s(&f, "CONOUT$", "w", stdout);
				freopen_s(&f, "CONOUT$", "w", stderr);
			}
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

		bool has_console()
		{
			DWORD mode{};
			return GetConsoleMode(output, &mode) != FALSE;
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
	}

	int run(const std::string& game_id)
	{
		auto* l = launcher::get();
		l->headless_ = true;

		if (!config::load())
		{
			config::save();
		}

		attach_console();
		overlay::set_listener(print_status);

		// a self update replaced this exe, so the link has to follow the new file
		steam_shortcuts::refresh_launcher_link();

		auto* const game = find_game(game_id);
		if (!game_id.empty() && !game)
		{
			message(std::format("Unknown game \"{}\".", game_id));
			return 1;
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

		if (game && l->online_ && config::info.auto_patch_updates)
		{
			tools::check_tools_for_updates(game->id, progress);
		}

		if (game && !bootstrapper::can_launch(*game))
		{
			message("Plutonium is not ready to start. Open the launcher to repair it.");
			Sleep(5000);
			return 1;
		}

		if (updater::pluto::failed())
		{
			message("Could not update Plutonium, continuing with the installed version.");
		}

		if (game)
		{
			const auto warning = dxvk::sync(config::get_game_settings(game->id),
				l->online_, progress);
			if (!warning.empty())
			{
				message(warning);
				if (!has_console())
				{
					MessageBoxW(nullptr, utils::string::convert(warning).c_str(),
						L"Competitive Plutonium Launcher", MB_OK | MB_ICONWARNING);
				}
			}
			message(std::format("Starting {}...", game->name));
		}

		return 0;
	}
}
