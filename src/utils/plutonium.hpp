#pragma once

namespace utils::plutonium
{
	std::filesystem::path get_local_appdata();
	std::filesystem::path get_launcher_data_path();
	std::filesystem::path get_regular_install_path();
	std::filesystem::path get_install_path(const config::user_config& settings = config::info);

	bool same_install_path(const std::filesystem::path& left, const std::filesystem::path& right);
	const char* install_path_error(const std::filesystem::path& path);
	const char* install_path_error(const config::user_config& settings = config::info);
	void require_install_path();
}
