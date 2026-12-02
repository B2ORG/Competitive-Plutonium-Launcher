#pragma once

namespace config
{
	struct game_settings
	{
		std::string id, install_path, additional_args;
		bool compatibility_mode = false;
		bool steam_shortcut = false;
		bool install_dxvk = false;

		JS_OBJ(id, install_path, additional_args, compatibility_mode, steam_shortcut, install_dxvk);
	};

	struct user_config
	{
		std::string username = "Unknown Soldier", last_game;
		std::vector<game_settings> games;
		bool show_startup_cinematic = true;
		bool migrated_pluto_files = false;
		bool auto_patch_updates = true;
		bool close_on_launch = true;
		bool show_debug_console = false;
		bool use_legacy_dxvk = false;

		JS_OBJ(username, last_game, games, show_startup_cinematic,
			migrated_pluto_files, auto_patch_updates, close_on_launch, show_debug_console, use_legacy_dxvk);
	};

	extern user_config info;

	game_settings& get_game_settings(const std::string& id);

	void save();
	bool load();
}
