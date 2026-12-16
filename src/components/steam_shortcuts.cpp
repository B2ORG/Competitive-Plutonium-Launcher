#include <std_include.hpp>

#include "steam_shortcuts.hpp"
#include "localization.hpp"
#include "profiles.hpp"
#include <utils/finally.hpp>
#include <utils/plutonium.hpp>
#include <utils/steam_shortcut_store.hpp>

#include <charconv>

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

		void write_batch(const std::filesystem::path& path, const std::string& game_id,
			const unsigned int profile_id)
		{
			std::string script = "@echo off\r\nsetlocal DisableDelayedExpansion\r\n"
				"chcp 65001 >nul\r\ncd /d \"%~dp0\" || exit /b 1\r\n";
			const auto launcher = utils::io::path_to_utf8(utils::nt::library{}.get_path());
			const auto link = utils::string::convert(launcher_link());
			script += "set \"launcher=" + utils::string::replace(launcher, "%", "%%")
				+ "\"\r\n";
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
			script += "if not exist \"%launcher%\" (echo Open the launcher to refresh this shortcut. & exit /b 1)\r\n";
			script += std::format("\"%launcher%\" --headless {} --profile {}\r\nexit /b %errorlevel%\r\n",
				game_id, profile_id);

			if (utils::io::read_file(path.wstring()) != script && !utils::io::write_file_atomically(path, script))
			{
				throw std::runtime_error(localization::c_str(localization::entry::steam_err_write_batch));
			}
		}

		constexpr std::string_view batch_prefix = "pluto-oldstable-";

		std::string batch_name(const unsigned int id, const unsigned int legacy_id, const std::string& game)
		{
			return id == legacy_id ? std::format("{}{}.bat", batch_prefix, game)
				: std::format("{}{}-{}.bat", batch_prefix, id, game);
		}

		bool is_managed_batch(std::string_view batch, const std::vector<launcher::game*>& games)
		{
			if (!batch.starts_with(batch_prefix) || !batch.ends_with(".bat"))
			{
				return false;
			}
			batch.remove_prefix(batch_prefix.size());
			batch.remove_suffix(4);
			if (const auto dash = batch.find('-'); dash != std::string_view::npos)
			{
				unsigned int id = 0;
				const auto end = batch.data() + dash;
				const auto [ptr, error] = std::from_chars(batch.data(), end, id);
				if (error != std::errc{} || ptr != end || !id || batch.front() == '0')
				{
					return false;
				}
				batch.remove_prefix(dash + 1);
			}
			return std::ranges::any_of(games, [&](const auto* game) { return game->id == batch; });
		}

		std::string shortcut_name(const std::string& game, std::string profile)
		{
			// Binary VDF stores UTF-8 strings directly. Keep punctuation and remove control bytes.
			std::erase_if(profile, [](const unsigned char ch) { return ch < 32 || ch == 127; });
			utils::string::trim(profile);
			auto name = "Plutonium Oldstable " + utils::string::to_upper(game);
			if (!profile.empty() && _stricmp(profile.c_str(), "Default") != 0)
			{
				name += " (" + profile + ")";
			}
			return name;
		}

		// Returns a warning when some profile's shortcuts had to be left as they are.
		std::string sync_games(const profiles::index& state,
			const std::vector<std::optional<config::user_config>>& settings)
		{
			const auto launcher_data = utils::plutonium::get_launcher_data_path();
			const auto games = launcher::get()->get_supported_games();
			std::vector<utils::steam::shortcut> shortcuts;
			std::unordered_set<std::string> unreadable_batches;
			std::string warning;
			for (size_t i = 0; i < state.entries.size(); ++i)
			{
				const auto& profile = state.entries[i];
				if (!settings[i])
				{
					// Without its settings, keep whatever shortcuts this profile has now.
					for (const auto* game : games)
					{
						unreadable_batches.insert(batch_name(profile.id, state.legacy_shortcuts_profile, game->id));
					}
					warning = localization::format(localization::entry::steam_warn_unreadable_profile, profile.name);
					continue;
				}

				const auto& configured_games = settings[i]->games;
				for (const auto* game : games)
				{
					const auto configured = std::ranges::find(configured_games, game->id, &config::game_settings::id);
					if (configured == configured_games.end() || !configured->steam_shortcut)
					{
						continue;
					}
					const auto batch = batch_name(profile.id, state.legacy_shortcuts_profile, game->id);
					write_batch(launcher_data / batch, game->id, profile.id);
					shortcuts.push_back({ batch, shortcut_name(game->id, profile.name) });
				}
			}

			if (!shortcuts.empty())
			{
				write_launcher_link(launcher_data / launcher_link());
			}
			const auto managed = [&](const std::string_view batch)
			{
				return is_managed_batch(batch, games) && !unreadable_batches.contains(std::string{ batch });
			};
			utils::steam::sync_shortcuts(launcher_data, shortcuts, managed);

			if (std::filesystem::is_directory(launcher_data))
			{
				for (const auto& file : std::filesystem::directory_iterator(launcher_data))
				{
					const auto batch = utils::io::path_to_utf8(file.path().filename());
					if (managed(batch) && !file.is_directory()
						&& std::ranges::find(shortcuts, batch, &utils::steam::shortcut::batch) == shortcuts.end())
					{
						std::filesystem::remove(file.path());
					}
				}
				if (shortcuts.empty() && unreadable_batches.empty())
				{
					std::error_code error;
					std::filesystem::remove(launcher_data / launcher_link(), error);
				}
			}
			return warning;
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
			profiles::read_shortcut_settings([](const profiles::index& state,
				const std::vector<std::optional<config::user_config>>& settings)
			{
				sync_status = sync_games(state, settings);
			});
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
					sync_status = localization::get(localization::entry::steam_err_reopen_failed);
				}
			}
			else if (!restarting_steam.empty() && now >= restart_deadline)
			{
				restarting_steam.clear();
				sync_status = localization::get(localization::entry::steam_err_did_not_exit);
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
			localization::get_wide(localization::entry::steam_dialog_restart_body).c_str(),
			localization::get_wide(localization::entry::steam_dialog_restart_title).c_str(),
			MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
		{
			return;
		}

		const auto root = utils::steam::shortcut_root();
		if (root.empty() || !run_steam(owner, root, L"-shutdown"))
		{
			sync_status = localization::get(localization::entry::steam_err_request_restart);
			return;
		}
		restarting_steam = root;
		const auto now = std::chrono::steady_clock::now();
		restart_deadline = now + 60s;
		retry_at = now;
		sync_status = localization::get(localization::entry::steam_status_waiting_exit);
	}

	const std::string& status()
	{
		return sync_status;
	}
}
