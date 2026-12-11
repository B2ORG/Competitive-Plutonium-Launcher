#include <std_include.hpp>

#include "steam_shortcuts.hpp"
#include <utils/finally.hpp>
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

		// The batch files fall back to this when the launcher is no longer where it was, so moving it doesn't
		// stop the updates. Windows tracks where a shell link's target moves, even to another drive. Wine
		// has no such tracking, so there it's a hard link: the same file under a second name, which stays
		// valid wherever the original goes on the same filesystem.
		const wchar_t* launcher_link()
		{
			return utils::steam::under_wine() ? L"competitive-pluto.exe" : L"competitive-pluto.lnk";
		}

		void write_hard_link(const std::filesystem::path& path)
		{
			const auto self = utils::nt::library{}.get_path();
			std::error_code error;
			if (std::filesystem::equivalent(self, path, error))
			{
				return;
			}

			// on another filesystem there's no link, and no stale launcher left behind either
			std::filesystem::remove(path, error);
			if (!CreateHardLinkW(path.c_str(), self.c_str(), nullptr))
			{
				printf("Could not link the launcher for the Steam shortcuts (error %lu)\n", GetLastError());
			}
		}

		void write_launcher_link(const std::filesystem::path& path)
		{
			if (utils::steam::under_wine())
			{
				write_hard_link(path);
				return;
			}

			using Microsoft::WRL::ComPtr;
			const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
			const auto uninitialize = utils::finally([com]
			{
				if (SUCCEEDED(com))
				{
					CoUninitialize();
				}
			});

			ComPtr<IShellLinkW> link;
			ComPtr<IPersistFile> file;
			const auto self = utils::nt::library{}.get_path();
			if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
				|| FAILED(link->SetPath(self.c_str()))
				|| FAILED(link.As(&file))
				|| FAILED(file->Save(path.c_str(), TRUE)))
			{
				printf("Could not write the launcher link for the Steam shortcuts\n");
			}
		}

		// Prints where the link's launcher is now, or nothing when it's gone (the recycle bin counts as gone).
		// Kept readable since players may open the batch file. Resolve(5) means no prompts, and save the new path.
		std::string find_launcher_command()
		{
			const auto name = utils::string::convert(launcher_link());
			return "powershell -NoProfile -NonInteractive -Command \""
				"[Console]::OutputEncoding = [Text.Encoding]::UTF8; "
				"$item = (New-Object -ComObject Shell.Application).NameSpace((Get-Location).Path).ParseName('" + name + "'); "
				"if ($item) { $link = $item.GetLink; $link.Resolve(5); "
				"if ($link.Path -like '*.exe' -and (Test-Path -LiteralPath $link.Path -PathType Leaf)) { $link.Path } }\"";
		}

		void write_batch(const std::filesystem::path& path, const launcher::game& game,
			const config::game_settings& settings)
		{
			std::string script = "@echo off\r\nsetlocal DisableDelayedExpansion\r\n"
				"chcp 65001 >nul\r\ncd /d \"%~dp0\" || exit /b 1\r\n";
			// Update everything before the game starts. It goes first since it can rename the bootstrapper.
			const auto launcher = utils::nt::library{}.get_path().u8string();
			const auto link = utils::string::convert(launcher_link());
			const auto install_folder = utils::plutonium::get_install_path().u8string();
			script += "rem Check for launcher, Plutonium and tool updates before starting the game.\r\n";
			script += escape_cmd(std::format("set \"launcher={}\"", std::string{ launcher.begin(), launcher.end() }))
				+ "\r\n";
			script += escape_cmd(std::format("set \"CPL_SHORTCUT_INSTALL_FOLDER={}\"",
				std::string{ install_folder.begin(), install_folder.end() })) + "\r\n";
			if (utils::steam::under_wine())
			{
				script += std::format("rem If the launcher was moved since it last ran, use {}, a hard link to it.\r\n"
					"if not exist \"%launcher%\" set \"launcher=%~dp0{}\"\r\n", link, link);
			}
			else
			{
				script += std::format("rem If the launcher was moved since it last ran, ask Windows where {} points now.\r\n",
					link);
				script += "if not exist \"%launcher%\" for /f \"delims=\" %%p in ('" + find_launcher_command()
					+ " 2^>nul') do set \"launcher=%%p\"\r\n";
			}
			if (!config::info.plutonium_install_path.empty())
			{
				script += "if not exist \"%launcher%\" (echo Open the launcher to refresh this shortcut. & exit /b 1)\r\n";
			}
			script += std::format("if exist \"%launcher%\" (\"%launcher%\" --headless {} || exit /b 1)\r\n", game.id);
			script += "pushd \"%CPL_SHORTCUT_INSTALL_FOLDER%\" || exit /b 1\r\n";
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
			script += "set \"result=%errorlevel%\"\r\npopd\r\nexit /b %result%\r\n";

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
			const auto launcher_data = utils::plutonium::get_launcher_data_path();
			const auto& games = config::info.games;
			std::vector<utils::steam::shortcut> shortcuts;
			std::vector<std::filesystem::path> disabled_batches;
			bool missing_folder = false;
			for (const auto* game : launcher::get()->get_supported_games())
			{
				const auto batch = std::format("pluto-oldstable-{}.bat", game->id);
				const auto path = launcher_data / batch;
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
			const auto any_enabled = std::ranges::any_of(shortcuts, &utils::steam::shortcut::enabled);
			if (any_enabled)
			{
				write_launcher_link(launcher_data / launcher_link());
			}
			if (!disabled_batches.empty() || any_enabled)
			{
				utils::steam::sync_shortcuts(launcher_data, shortcuts);
				for (const auto& path : disabled_batches)
				{
					std::filesystem::remove(path);
				}
				if (!any_enabled)
				{
					std::error_code error;
					std::filesystem::remove(launcher_data / launcher_link(), error);
				}
			}
			if (missing_folder)
			{
				sync_status = "Set a game folder for each enabled Steam shortcut.";
			}
		}
	}

	void refresh_launcher_link()
	{
		const auto path = utils::plutonium::get_launcher_data_path() / launcher_link();
		if (std::filesystem::exists(path))
		{
			write_launcher_link(path);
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
