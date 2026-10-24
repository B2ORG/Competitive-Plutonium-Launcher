#pragma once

namespace config
{
	struct game_info
	{
		std::string slug, install_path;
		std::vector<std::string> launch_args;
		bool compatibility_mode;

		JS_OBJ(slug, install_path, launch_args, compatibility_mode);
	};

	struct user_config
	{
		std::string username;
		size_t last_played_id;
		std::vector<game_info> game_settings;
		bool show_startup_cinematic;

		JS_OBJ(username, last_played_id, game_settings, show_startup_cinematic);
	};

	extern user_config info;

	game_info& get_game_info(const std::string& slug);

	void save_defaults();
	void save();
	bool load();
}
