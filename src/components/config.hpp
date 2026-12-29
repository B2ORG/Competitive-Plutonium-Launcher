#pragma once

namespace config
{
	struct game_settings
	{
		std::string id, install_path, additional_args;
		bool compatibility_mode = false;
		bool steam_shortcut = false;
		std::string dxvk_branch; // empty = none, otherwise "3.x" or "1.x"

		JS_OBJ(id, install_path, additional_args, compatibility_mode, steam_shortcut, dxvk_branch);
	};

	struct tool_selection
	{
		std::string game_id;
		std::vector<std::string> ids;

		bool operator==(const tool_selection&) const = default;
		JS_OBJ(game_id, ids);
	};

	using tool_selections = std::vector<tool_selection>;

	struct user_config
	{
		std::string username = "Unknown Soldier", last_game;
		std::vector<game_settings> games;
		bool show_startup_cinematic = true;
		bool migrated_pluto_files = false;
		bool auto_patch_updates = true;
		bool close_on_launch = true;
		bool show_debug_console = false;
		std::string plutonium_install_path;
		std::optional<tool_selections> wanted_tools;
		std::string language = "en";

#ifdef CPL_MANIFEST_TOOLS
		bool quarantine_unknown_scripts = false;
		bool background_updates = false;

		bool allow_background_updates() const
		{
			return auto_patch_updates && !close_on_launch && background_updates;
		}

		JS_OBJ(username, last_game, games, show_startup_cinematic,
			migrated_pluto_files, auto_patch_updates, close_on_launch, show_debug_console,
			plutonium_install_path, wanted_tools, language, quarantine_unknown_scripts, background_updates);
#else
		JS_OBJ(username, last_game, games, show_startup_cinematic,
			migrated_pluto_files, auto_patch_updates, close_on_launch, show_debug_console,
			plutonium_install_path, wanted_tools, language);
#endif
	};

	extern user_config info;

	game_settings& get_game_settings(const std::string& id);

	// saves the active profile and launcher-config.json
	bool save();
	// why the last save() failed, empty after a successful one
	const std::string& save_error();
	// launcher-config.json only
	bool save_live(const user_config& settings = info);
	bool load();
}
