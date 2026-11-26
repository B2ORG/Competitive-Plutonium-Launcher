#include <std_include.hpp>

#include "steam_shortcuts.hpp"
#include <utils/plutonium.hpp>
#include <utils/steam_shortcut_store.hpp>

namespace steam_shortcuts
{
	namespace
	{
		std::string sync_status;
		bool waiting_for_steam = false;
		std::chrono::steady_clock::time_point retry_at;
		std::chrono::steady_clock::time_point restart_deadline;
		std::filesystem::path restarting_steam;

		bool run_steam(HWND owner, const std::filesystem::path& root, const wchar_t* args)
		{
			const auto executable = root / "steam.exe";
			return reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", executable.c_str(),
				args, root.c_str(), SW_SHOWNORMAL)) > 32;
		}

		std::string quote_argument(const std::string& value)
		{
			std::string result = "\"";
			size_t backslashes = 0;
			for (const auto ch : value)
			{
				if (ch == '\\')
				{
					++backslashes;
					continue;
				}
				result.append(ch == '"' ? 2 * backslashes + 1 : backslashes, '\\');
				backslashes = 0;
				result += ch;
			}
			result.append(2 * backslashes, '\\');
			return result + '"';
		}

		std::string batch_path(const std::string& path)
		{
			if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, nullptr, 0))
			{
				return path;
			}
			// Windows library discovery can store paths in the system code page.
			const auto utf8 = std::filesystem::path(path).u8string();
			return { utf8.begin(), utf8.end() };
		}

		std::string escape_cmd(const std::string& args)
		{
			std::string escaped;
			bool quoted = false;
			for (const auto ch : args)
			{
				switch (ch)
				{
				case '"':
					quoted = !quoted;
					break;
				case '%':
					escaped += '%';
					break;
				case '&': case '|': case '<': case '>': case '(': case ')': case '^':
					if (!quoted)
					{
						escaped += '^';
					}
					break;
				case '\r': case '\n': case '\0':
					escaped += ' ';
					continue;
				}
				escaped += ch;
			}
			return escaped;
		}

		void write_batch(const std::filesystem::path& path, const launcher::game& game,
			const config::game_settings& settings)
		{
			std::string script = "@echo off\r\nsetlocal DisableDelayedExpansion\r\n"
				"chcp 65001 >nul\r\ncd /d \"%~dp0\" || exit /b 1\r\n";
			const std::string standard = "\"bin\\plutonium-bootstrapper-win32.exe\"";
			const auto target = settings.compatibility_mode
				? std::format("\"bin\\{}\"", game.vanilla_binary_name) : standard;

			if (settings.compatibility_mode)
			{
				script += std::format("if exist {} move /y {} {} >nul || exit /b 1\r\n",
					standard, standard, target);
			}
			// The launcher can leave the bootstrapper under another game's compatibility name.
			for (const auto* supported : launcher::get()->get_supported_games())
			{
				const auto renamed = std::format("\"bin\\{}\"", supported->vanilla_binary_name);
				if (renamed != target)
				{
					script += std::format("if not exist {} if exist {} move /y {} {} >nul\r\n",
						target, renamed, renamed, target);
				}
			}
			const auto args = std::format(
				"{} {} -lan +name {} +set cg_flashScriptHashes 1 +set cg_drawIdentifier 1 {}",
				game.binary_name, quote_argument(batch_path(settings.install_path)),
				quote_argument(config::info.username), settings.additional_args);
			script += target + " " + escape_cmd(args) + "\r\n";

			if (utils::io::read_file(path.wstring()) == script)
			{
				return;
			}
			std::filesystem::create_directories(path.parent_path());
			auto temp = path;
			temp += std::format(".{}.tmp", GetCurrentProcessId());
			std::ofstream file(temp, std::ios::binary | std::ios::trunc);
			file.write(script.data(), static_cast<std::streamsize>(script.size()));
			file.close();
			if (!file.good() || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
			{
				std::error_code error;
				std::filesystem::remove(temp, error);
				throw std::runtime_error("Could not write the shortcut's batch file.");
			}
		}

		void sync_games()
		{
			const auto oldstable = utils::plutonium::get_appdata_path();
			const auto& games = config::info.games;
			std::vector<utils::steam::shortcut> shortcuts;
			std::vector<std::filesystem::path> disabled_batches;
			bool missing_folder = false;
			for (const auto* game : launcher::get()->get_supported_games())
			{
				const auto batch = std::format("pluto-oldstable-{}.bat", game->id);
				const auto path = oldstable / batch;
				const auto settings = std::ranges::find(games, game->id, &config::game_settings::id);
				const auto requested = settings != games.end() && settings->steam_shortcut;
				const auto enabled = requested && !settings->install_path.empty();
				missing_folder |= requested && !enabled;
				shortcuts.push_back({ batch, "Plutonium Oldstable " + utils::string::to_upper(game->id),
					enabled });
				if (enabled)
				{
					write_batch(path, *game, *settings);
				}
				else if (std::filesystem::exists(path))
				{
					disabled_batches.push_back(path);
				}
			}
			if (!disabled_batches.empty() || std::ranges::any_of(shortcuts, &utils::steam::shortcut::enabled))
			{
				utils::steam::sync_shortcuts(oldstable, shortcuts);
				for (const auto& path : disabled_batches)
				{
					std::filesystem::remove(path);
				}
			}
			if (missing_folder)
			{
				sync_status = "Set a game folder for each enabled Steam shortcut.";
			}
		}
	}

	void sync()
	{
		if (!restarting_steam.empty())
		{
			return;
		}
		waiting_for_steam = false;
		sync_status.clear();
		try
		{
			sync_games();
		}
		catch (const utils::steam::client_running& error)
		{
			waiting_for_steam = true;
			retry_at = std::chrono::steady_clock::now() + 3s;
			sync_status = error.what();
		}
		catch (const std::exception& error)
		{
			sync_status = error.what();
		}
	}

	void retry_pending()
	{
		if (!waiting_for_steam)
		{
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		if (now < retry_at)
		{
			return;
		}
		retry_at = now + (restarting_steam.empty() ? 3s : 500ms);
		try
		{
			const auto root = restarting_steam.empty() ? utils::steam::shortcut_root() : restarting_steam;
			if (!utils::steam::is_client_running(root))
			{
				const auto reopen = !restarting_steam.empty();
				restarting_steam.clear();
				sync();
				if (reopen && !run_steam(nullptr, root, nullptr))
				{
					sync_status = "Steam could not reopen. Open Steam manually.";
				}
			}
			else if (!restarting_steam.empty() && now >= restart_deadline)
			{
				restarting_steam.clear();
				sync_status = "Steam did not exit. Close running games and try again.";
				retry_at = now + 3s;
			}
		}
		catch (const std::exception& error)
		{
			restarting_steam.clear();
			waiting_for_steam = false;
			sync_status = error.what();
		}
	}

	bool can_restart_steam()
	{
		return waiting_for_steam && restarting_steam.empty() && !utils::steam::under_wine();
	}

	void restart_steam(const HWND owner)
	{
		if (!can_restart_steam() || MessageBoxW(owner,
			L"Restarting Steam is going to close all games launched through Steam.\n\nRestart Steam now?",
			L"Restart Steam", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
		{
			return;
		}

		const auto root = utils::steam::shortcut_root();
		if (root.empty() || !run_steam(owner, root, L"-shutdown"))
		{
			sync_status = "Could not request a Steam restart. Exit Steam manually.";
			return;
		}
		restarting_steam = root;
		const auto now = std::chrono::steady_clock::now();
		restart_deadline = now + 60s;
		retry_at = now;
		sync_status = "Waiting for Steam to exit. Keep the launcher open.";
	}

	const std::string& status()
	{
		return sync_status;
	}
}
