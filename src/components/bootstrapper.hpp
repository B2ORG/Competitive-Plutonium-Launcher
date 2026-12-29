#pragma once

namespace bootstrapper
{
	void restore_name();
	bool can_launch(const launcher::game& game);
	bool has_game(const std::filesystem::path& install_path, const launcher::game& game);
	// whether the Plutonium client is in the install folder's bin
	bool has_client(const std::filesystem::path& install_path);
	std::filesystem::path find_game_folder(const launcher::game& game);
	int run_shortcut(const launcher::game& game, const config::game_settings& settings);
	void run();
}
