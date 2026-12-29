#pragma once

namespace utils::plutonium
{
	std::filesystem::path get_local_appdata();
	std::filesystem::path get_launcher_data_path();
	std::filesystem::path get_regular_install_path();
	std::filesystem::path get_install_path(const config::user_config& settings = config::info);

#ifdef CPL_MANIFEST_TOOLS
	bool game_running(const std::filesystem::path& root);
	// Held only across process creation or a local commit, never a download.
	io::file_lock lock_game_files();

	// Check under the game-files lock. A different process may have failed
	// midway through a client update since our own startup check completed.
	inline bool recovery_pending(const std::filesystem::path& root)
	{
		return std::filesystem::exists(root / ".launcher-pluto-update" / "installing");
	}
#endif

	bool same_install_path(const std::filesystem::path& left, const std::filesystem::path& right);
	const char* install_path_error(const std::filesystem::path& path);
	const char* install_path_error(const config::user_config& settings = config::info);
	void require_install_path();
}
