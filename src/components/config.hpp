#pragma once

namespace config
{
	struct game_settings
	{
		std::string slug, install_path;
		std::vector<std::string> launch_args;
		bool compatibility_mode;

		JS_OBJ(slug, install_path, launch_args, compatibility_mode);
	};

	struct user_config
	{
		std::string username, last_game;
		std::vector<game_settings> games;
		bool show_startup_cinematic;

		JS_OBJ(username, last_game, games, show_startup_cinematic);
	};

	extern user_config info;

	game_settings& get_game_settings(const std::string& slug);

	void save_defaults();
	void save();
	bool load();
}
