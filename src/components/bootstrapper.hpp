#pragma once

namespace bootstrapper
{
	void restore_name();
	bool can_launch(const launcher::game& game);
	std::filesystem::path find_game_folder(const launcher::game& game);
	int run_shortcut(const launcher::game& game, const config::game_settings& settings);
	void run();
}
