#include <std_include.hpp>

#include "profiles.hpp"
#include "localization.hpp"
#include "steam_shortcuts.hpp"
#include "dxvk.hpp"
#include "updater.hpp"
#include "tools.hpp"

#include <ui/overlay.hpp>
#include <utils/plutonium.hpp>
#include <utils/steam_shortcut_store.hpp>

namespace profiles
{
	namespace
	{
		unsigned int loaded_profile = 0;
		bool can_save_snapshot = false;
		std::string last_save_error;
		std::optional<localization::entry> recovery_notice_entry;
		std::string recovery_notice;
		std::string active_profile_name;
		std::size_t profile_count = 0;
		std::unordered_set<std::string> loaded_game_folders;

		// what the title bar shows, kept from the last index this launcher read or wrote
		void remember_active(const index& state)
		{
			const auto active = std::ranges::find(state.entries, state.active, &entry::id);
			active_profile_name = active != state.entries.end() ? active->name : std::string{};
			profile_count = state.entries.size();
		}

		void log(const std::string& message)
		{
			const auto line = std::format("Profiles: {}\n", message);
			std::fprintf(stderr, "%s", line.c_str());
			OutputDebugStringA(line.c_str());
		}

		std::unique_ptr<utils::io::file_lock> lock_store(bool wait = true)
		{
			return std::make_unique<utils::io::file_lock>(data_directory() / "state.lock",
				localization::get(localization::entry::profiles_lock_name), wait ? std::function<bool()>{} : [] { return false; });
		}

		std::filesystem::path state_path()
		{
			return data_directory() / "state.json";
		}

		// the last index that was written successfully, used if state.json gets damaged
		std::filesystem::path state_backup_path()
		{
			return data_directory() / "state.json.bak";
		}

		std::filesystem::path snapshot_path(const unsigned int id)
		{
			return data_directory() / std::format("profile-{}.json", id);
		}

		template <typename T>
		bool read_json(const std::filesystem::path& path, T& value)
		{
			std::string data;
			if (!utils::io::read_file(path, &data))
			{
				return false;
			}

			// ParseContext reads one value. Check the entire file before accepting it.
			rapidjson::Document document;
			document.Parse<rapidjson::kParseValidateEncodingFlag>(data.data(), data.size());
			if (!document.IsObject() || data.find('\0') != std::string::npos)
			{
				return false;
			}

			JS::ParseContext context(data);
			return context.parseTo(value) == JS::Error::NoError;
		}

		index read_index()
		{
			index state;
			if (!read_json(state_path(), state) || !state.active
				|| !state.legacy_shortcuts_profile || state.legacy_shortcuts_profile >= state.next_id
				|| std::ranges::find(state.entries, state.active, &entry::id) == state.entries.end())
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_read_index));
			}

			std::unordered_set<unsigned int> ids;
			for (const auto& item : state.entries)
			{
				if (!item.id || item.id >= state.next_id || item.name.empty() || !ids.insert(item.id).second)
				{
					throw std::runtime_error(localization::c_str(localization::entry::profiles_err_invalid_entries));
				}
			}
			return state;
		}

		void write_index(const index& state)
		{
			const auto data = JS::serializeStruct(state);
			if (!utils::io::write_file_atomically(state_path(), data))
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_save_index));
			}
			if (!utils::io::write_file_atomically(state_backup_path(), data))
			{
				log("Could not update the profile index backup.");
			}
			remember_active(state);
		}

		// ids of the profile-N.json files that can be read, sorted
		std::vector<unsigned int> readable_profile_ids()
		{
			std::vector<unsigned int> ids;
			for (const auto& file : std::filesystem::directory_iterator(data_directory()))
			{
				const auto name = file.path().filename().string();
				if (!name.starts_with("profile-") || !name.ends_with(".json"))
				{
					continue;
				}

				const std::string_view digits(name.data() + 8, name.size() - 13);
				unsigned int id = 0;
				const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), id);
				config::user_config settings;
				if (error == std::errc{} && end == digits.data() + digits.size() && id && id < UINT_MAX
					&& read_json(file.path(), settings))
				{
					ids.push_back(id);
				}
			}
			std::ranges::sort(ids);
			return ids;
		}

		// state.json is unreadable or missing: rebuild it from the profile files so the launcher
		// isn't stuck. Names, the active profile and used ids come from the backup when it can be
		// read, so a deleted profile's id (which a Steam shortcut may still use) is not given out again.
		index rebuild_index()
		{
			const auto ids = readable_profile_ids();
			if (ids.empty())
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_unrecoverable));
			}

			index backup;
			const auto has_backup = read_json(state_backup_path(), backup);

			index state;
			auto names_lost = false;
			for (const auto id : ids)
			{
				const auto known = std::ranges::find(backup.entries, id, &entry::id);
				if (has_backup && known != backup.entries.end() && !known->name.empty())
				{
					state.entries.push_back({ id, known->name });
					continue;
				}
				names_lost = true;
				state.entries.push_back({ id, id == ids.front() ? "Default" : std::format("Profile {}", id) });
			}
			const auto exists = [&](const unsigned int id) { return std::ranges::contains(ids, id); };
			state.active = has_backup && exists(backup.active) ? backup.active : ids.front();
			state.next_id = std::max(ids.back() + 1, has_backup ? backup.next_id : 0u);
			state.legacy_shortcuts_profile = has_backup && backup.legacy_shortcuts_profile
				&& backup.legacy_shortcuts_profile < state.next_id ? backup.legacy_shortcuts_profile : ids.front();
			state.migrated_pluto_files = has_backup ? backup.migrated_pluto_files : config::info.migrated_pluto_files;

			auto corrupt = state_path();
			corrupt += ".corrupt";
			std::error_code ec;
			std::filesystem::copy_file(state_path(), corrupt, std::filesystem::copy_options::overwrite_existing, ec);
			write_index(state);
			recovery_notice_entry = names_lost
				? localization::entry::profiles_notice_rebuilt_names_lost
				: localization::entry::profiles_notice_restored_backup;
			recovery_notice = localization::get(*recovery_notice_entry);
			log(recovery_notice);
			return state;
		}

		void write_snapshot(const unsigned int id, const config::user_config& settings)
		{
			const auto data = JS::serializeStruct(settings);
			rapidjson::Document document;
			document.Parse(data.data(), data.size());
			if (!document.IsObject())
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_serialize_settings));
			}

			// Migration is a one-time launcher action. The index keeps its state across profiles.
			document.RemoveMember("migrated_pluto_files");
			rapidjson::StringBuffer buffer;
			rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
			if (!document.Accept(writer)
				|| !utils::io::write_file_atomically(snapshot_path(id), { buffer.GetString(), buffer.GetSize() }))
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_save_settings));
			}
		}

		void remember_game_folders()
		{
			loaded_game_folders.clear();
			for (const auto& game : config::info.games)
			{
				if (!game.install_path.empty())
				{
					loaded_game_folders.insert(game.id);
				}
			}
		}

		// Keeps what other launcher processes wrote to the active profile since it was loaded:
		// a tool selection and game folders that a Steam shortcut start detected. Game folders
		// are also copied into the live config so the open settings show them.
		void merge_disk_changes(config::user_config& settings, const config::user_config& on_disk)
		{
			if (!settings.wanted_tools && on_disk.wanted_tools
				&& settings.plutonium_install_path == on_disk.plutonium_install_path)
			{
				settings.wanted_tools = on_disk.wanted_tools;
			}

			for (const auto& game : on_disk.games)
			{
				if (game.install_path.empty() || loaded_game_folders.contains(game.id))
				{
					continue;
				}
				const auto live = std::ranges::find(config::info.games, game.id, &config::game_settings::id);
				if (live == config::info.games.end())
				{
					// Keep settings dialog pointers valid while it is open.
					settings.games.push_back(game);
				}
				else if (live->install_path.empty())
				{
					live->install_path = game.install_path;
					std::ranges::find(settings.games, game.id, &config::game_settings::id)->install_path = game.install_path;
				}
			}
		}

		config::user_config write_active_snapshot(const unsigned int id)
		{
			auto settings = config::info;
			config::user_config on_disk;
			if (read_json(snapshot_path(id), on_disk))
			{
				merge_disk_changes(settings, on_disk);
			}
			write_snapshot(id, settings);
			remember_game_folders();
			return settings;
		}

		unsigned int add_profile(index& state, std::string name)
		{
			// IDs are independent of display names and never reused by a valid index.
			while (state.next_id < UINT_MAX)
			{
				const auto id = state.next_id++;
				if (!std::filesystem::exists(snapshot_path(id)))
				{
					write_snapshot(id, config::info);
					state.entries.push_back({ id, std::move(name) });
					return id;
				}
			}
			throw std::runtime_error(localization::c_str(localization::entry::profiles_err_no_ids));
		}

		// Strict on purpose, unlike utils::string::from_utf8: invalid UTF-8 gives an empty
		// result, which validate_name rejects instead of guessing a code page.
		std::wstring wide_name(const std::string& name)
		{
			const auto bytes = static_cast<int>(name.size());
			const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), bytes, nullptr, 0);
			std::wstring result(length, L'\0');
			if (length)
			{
				MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), bytes, result.data(), length);
			}
			return result;
		}

		std::string validate_name(const index& state, std::string name, const unsigned int ignored_id = 0)
		{
			constexpr auto whitespace = " \t\r\n\v\f";
			const auto first = name.find_first_not_of(whitespace);
			if (first == std::string::npos)
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_empty_name));
			}

			name = name.substr(first, name.find_last_not_of(whitespace) - first + 1);
			const auto wide = wide_name(name);
			if (wide.empty() || wide.size() > 48 || std::ranges::any_of(name, [](const unsigned char c)
				{ return c < 32 || c == 127; }))
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_invalid_name));
			}

			for (const auto& item : state.entries)
			{
				const auto existing = wide_name(item.name);
				if (item.id != ignored_id
					&& CompareStringOrdinal(wide.c_str(), -1, existing.c_str(), -1, TRUE) == CSTR_EQUAL)
				{
					throw std::runtime_error(localization::c_str(localization::entry::profiles_err_duplicate_name));
				}
			}
			return name;
		}

		auto find_entry(index& state, const unsigned int id)
		{
			const auto item = std::ranges::find(state.entries, id, &entry::id);
			if (item == state.entries.end())
			{
				throw std::runtime_error(localization::format(localization::entry::profiles_err_not_found, id));
			}
			return item;
		}

		config::user_config read_profile(const unsigned int id)
		{
			config::user_config settings;
			if (!read_json(snapshot_path(id), settings))
			{
				throw std::runtime_error(localization::format(localization::entry::profiles_err_missing_settings, id));
			}
			return settings;
		}

		void migrate_tool_selections(const index& state)
		{
			// Several profiles can share one install. Capture every legacy selection
			// before any of them can change the files in that install.
			for (const auto& entry : state.entries)
			{
				config::user_config settings;
				if (read_json(snapshot_path(entry.id), settings) && tools::migrate_selection(settings))
				{
					write_snapshot(entry.id, settings);
				}
			}
		}

		void check_active(const index& state)
		{
			if (state.active != loaded_profile)
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_changed_elsewhere));
			}
		}

		// Runs the settings-change hooks once the new profile is active.
		void apply_switched_config(const config::user_config& previous)
		{
			localization::set_language(config::info.language);
			launcher::set_game_selection(config::info.last_game);
			steam_shortcuts::sync();

			// profiles can use a different Plutonium install folder
			if (previous.plutonium_install_path != config::info.plutonium_install_path)
			{
				updater::pluto::start();
			}

			tools::queue_reconcile();
			// installs, switches or removes DXVK for games whose branch or folder changed
			dxvk::on_settings_saved();
		}
	}

	const std::filesystem::path& data_directory()
	{
		static const auto path = []
		{
			if (utils::steam::under_wine())
			{
				const auto home = utils::steam::wine_home();
				if (!home.empty())
				{
					return home / ".competitive-plutonium-launcher";
				}

				log("Could not resolve the Wine home directory. Using LocalAppData.");
			}

			return utils::plutonium::get_local_appdata() / "competitive-plutonium-launcher";
		}();
		return path;
	}

	bool load(const bool live_config_valid, const bool may_write_live)
	{
		try
		{
			const auto lock = lock_store();
			// state.json can also go missing (a cleanup tool, antivirus) while the profiles are still there
			if (!std::filesystem::exists(state_path()) && readable_profile_ids().empty())
			{
				index state;
				// ids from a lost store stay used, their Steam shortcuts may still exist
				index backup;
				const auto has_backup = read_json(state_backup_path(), backup);
				if (has_backup)
				{
					state.next_id = std::max(state.next_id, backup.next_id);
				}
				tools::migrate_selection(config::info);
				state.active = add_profile(state, "Default");
				// the unnumbered shortcut files keep belonging to the lost profile
				state.legacy_shortcuts_profile = has_backup && backup.legacy_shortcuts_profile
					&& backup.legacy_shortcuts_profile < state.next_id ? backup.legacy_shortcuts_profile : state.active;
				state.migrated_pluto_files = config::info.migrated_pluto_files;
				write_index(state);
				loaded_profile = state.active;
				can_save_snapshot = true;
				remember_game_folders();
				return false;
			}

			index state;
			try
			{
				state = read_index();
			}
			catch (const std::exception& e)
			{
				log(e.what());
				state = rebuild_index();
			}
			loaded_profile = state.active;
			remember_active(state);
			migrate_tool_selections(state);
			const auto migrated = config::info.migrated_pluto_files || state.migrated_pluto_files;
			can_save_snapshot = live_config_valid;
			config::user_config settings;
			if (!read_json(snapshot_path(state.active), settings))
			{
				config::info.migrated_pluto_files = migrated;
				remember_game_folders();
				log("The active profile could not be read. Keeping the live settings.");
				return false;
			}

			settings.migrated_pluto_files = migrated;
			const auto refresh_live = !live_config_valid
				|| JS::serializeStruct(config::info) != JS::serializeStruct(settings);
			config::info = std::move(settings);
			localization::set_language(config::info.language);
			can_save_snapshot = true;
			remember_game_folders();
			if (refresh_live && may_write_live && !config::save_live())
			{
				log("Could not refresh launcher-config.json from the active profile.");
			}
			return true;
		}
		catch (const std::exception& e)
		{
			log(e.what());
			return false;
		}
	}

	bool save()
	{
		try
		{
			if (loaded_profile)
			{
				const auto lock = lock_store();
				auto state = read_index();
				check_active(state);
				remember_active(state);
				if (!can_save_snapshot)
				{
					throw std::runtime_error(localization::c_str(localization::entry::profiles_err_recover_active));
				}

				if (config::info.migrated_pluto_files && !state.migrated_pluto_files)
				{
					state.migrated_pluto_files = true;
					write_index(state);
				}
				const auto settings = write_active_snapshot(state.active);
				// The profile is saved at this point. launcher-config.json is only a copy for
				// older tools, so failing to refresh it doesn't undo the save.
				if (!config::save_live(settings))
				{
					log("Saved the profile, but could not refresh launcher-config.json.");
				}
			}
			else if (!config::save_live())
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_write_live));
			}

			last_save_error.clear();
			return true;
		}
		catch (const std::exception& e)
		{
			log(e.what());
			last_save_error = e.what();
			return false;
		}
	}

	const std::string& save_error()
	{
		return last_save_error;
	}

	const std::string& load_notice()
	{
		if (recovery_notice_entry)
		{
			recovery_notice = localization::get(*recovery_notice_entry);
		}
		return recovery_notice;
	}

	const std::string& active_name()
	{
		return active_profile_name;
	}

	std::size_t count()
	{
		return profile_count;
	}

	index list()
	{
		const auto lock = lock_store();
		auto state = read_index();
		check_active(state);
		remember_active(state);
		return state;
	}

	void read_shortcut_settings(const std::function<void(const index&,
		const std::vector<std::optional<config::user_config>>&)>& sync)
	{
		const auto lock = lock_store();
		const auto state = read_index();
		std::vector<std::optional<config::user_config>> settings;
		for (const auto& item : state.entries)
		{
			try
			{
				settings.emplace_back(read_profile(item.id));
			}
			catch (const std::exception& e)
			{
				log(e.what());
				settings.emplace_back(std::nullopt);
			}
		}
		// Hold the store lock until the batch and VDF changes are published.
		sync(state, settings);
	}

	std::vector<config::user_config> read_all_settings(bool wait)
	{
		const auto lock = lock_store(wait);
		const auto state = read_index();
		std::vector<config::user_config> settings;
		for (const auto& item : state.entries)
		{
			settings.push_back(read_profile(item.id));
		}
		return settings;
	}

	config::user_config load_for_launch(const unsigned int id)
	{
		const auto lock = lock_store();
		index state;
		try
		{
			state = read_index();
		}
		catch (const std::exception& e)
		{
			log(e.what());
			throw std::runtime_error(localization::c_str(localization::entry::profiles_err_list_unreadable_launch));
		}
		if (std::ranges::find(state.entries, id, &entry::id) == state.entries.end())
		{
			throw std::runtime_error(localization::c_str(localization::entry::profiles_err_deleted_shortcut));
		}
		migrate_tool_selections(state);
		return read_profile(id);
	}

	std::string save_detected_game_folder(const unsigned int id, const std::string& game_id, const std::string& folder)
	{
		const auto lock = lock_store();
		auto state = read_index();
		find_entry(state, id);
		auto settings = read_profile(id);
		const auto game = std::ranges::find(settings.games, game_id, &config::game_settings::id);
		if (game == settings.games.end())
		{
			settings.games.push_back({ .id = game_id, .install_path = folder });
		}
		else if (!game->install_path.empty())
		{
			return game->install_path;
		}
		else
		{
			game->install_path = folder;
		}
		write_snapshot(id, settings);
		return folder;
	}

	unsigned int create(std::string name)
	{
		unsigned int id;
		{
			const auto lock = lock_store();
			auto state = read_index();
			check_active(state);
			id = add_profile(state, validate_name(state, std::move(name)));
			write_index(state);
		}
		steam_shortcuts::sync();
		return id;
	}

	void rename(const unsigned int id, std::string name)
	{
		{
			const auto lock = lock_store();
			auto state = read_index();
			check_active(state);
			find_entry(state, id)->name = validate_name(state, std::move(name), id);
			write_index(state);
		}
		steam_shortcuts::sync();
	}

	void remove(const unsigned int id)
	{
		{
			const auto lock = lock_store();
			auto state = read_index();
			check_active(state);
			if (id == state.active || state.entries.size() == 1)
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_cannot_delete_active));
			}

			state.entries.erase(find_entry(state, id));
			write_index(state);
			if (!utils::io::remove_file(snapshot_path(id)))
			{
				log("Could not remove the deleted profile's settings file.");
			}
		}
		steam_shortcuts::sync();
	}

	bool switching_blocked()
	{
#ifdef CPL_MANIFEST_TOOLS
		if (overlay::busy(overlay::task_slot::patches)) return true;
#endif
		return overlay::busy(overlay::task_slot::foreground) || overlay::busy(overlay::task_slot::background);
	}

	void switch_to(const unsigned int id)
	{
		if (switching_blocked())
		{
			throw std::runtime_error(localization::c_str(localization::entry::profiles_err_wait_busy));
		}

		const auto previous = config::info;
		{
			const auto lock = lock_store();
			auto state = read_index();
			check_active(state);
			if (id == state.active)
			{
				return;
			}

			migrate_tool_selections(state);
			config::user_config settings;
			if (!read_json(snapshot_path(find_entry(state, id)->id), settings))
			{
				throw std::runtime_error(localization::c_str(localization::entry::profiles_err_corrupt_settings));
			}

			if (can_save_snapshot)
			{
				write_active_snapshot(state.active);
			}

			state.active = id;
			state.migrated_pluto_files |= config::info.migrated_pluto_files;
			settings.migrated_pluto_files = state.migrated_pluto_files;
			write_index(state);
			config::info = std::move(settings);
			loaded_profile = id;
			can_save_snapshot = true;
			remember_game_folders();

			// The snapshot and index are already committed. Publish the live copy under the same lock.
			if (!config::save_live())
			{
				log("Switched the profile, but could not refresh launcher-config.json.");
			}
		}

		apply_switched_config(previous);
	}
}
