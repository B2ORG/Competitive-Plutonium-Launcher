#pragma once

namespace components::pluto_updater
{
	struct file_info
	{
		std::string name;
		std::string hash;
	};

	struct cdn_info
	{
		std::string product;
		unsigned int revision;
		std::string base_url;
		std::vector<file_info> files;
	};

	void run();
}
