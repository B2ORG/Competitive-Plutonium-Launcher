#pragma once

namespace utils::steam
{
	std::string get_install_path();
	std::vector<std::filesystem::path> get_library_paths();
	std::filesystem::path get_steamapps_common();
}
