#pragma once

namespace tools
{
	struct search
	{
		std::filesystem::path root;
		std::string name;
	};

	void migrate_files();
}
