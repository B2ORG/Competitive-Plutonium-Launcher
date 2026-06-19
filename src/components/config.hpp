#pragma once

namespace components::config
{
	struct runner_info
	{
		std::string username;
		std::filesystem::path game_folder;
		std::vector<std::string> extra_args;
	};

	runner_info read_config(const std::filesystem::path& config_path);
}
