#pragma once

namespace migrator
{
	struct search
	{
		std::filesystem::path root;
		std::string name;
	};

	void run();
}
