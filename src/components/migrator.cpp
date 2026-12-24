#include <std_include.hpp>

#include "migrator.hpp"

#include <utils/plutonium.hpp>

namespace migrator
{
	namespace
	{
		const std::vector<std::filesystem::path> paths
		{
			"storage\\t4\\players",
			"storage\\t4\\mods",
			"storage\\t4\\raw",

			"storage\\t5\\players",
			"storage\\t5\\images",
			"storage\\t5\\mods",

			"storage\\t6\\players",
			"storage\\t6\\images",
			"storage\\t6\\mods",

            "demonware",
			"plugins",
		};

		void copy_if_missing(const std::filesystem::path& old_appdata,
			const std::filesystem::path& new_appdata,
			const std::filesystem::path& relative)
		{
			const auto from = old_appdata / relative;
			const auto to = new_appdata / relative;

			if (!std::filesystem::exists(from) || std::filesystem::exists(to))
			{
				return;
			}

			auto temp = to; // intentional copy
			temp += ".copying";

			std::filesystem::remove_all(temp);
			std::filesystem::create_directories(to.parent_path());

			if (std::filesystem::is_directory(from))
			{
				std::filesystem::copy(from, temp, std::filesystem::copy_options::recursive);
			}
			else
			{
				std::filesystem::copy_file(from, temp);
			}

			std::filesystem::rename(temp, to);
		}
	}

	bool run()
	{
		if (utils::plutonium::install_path_error())
		{
			return false;
		}
		const auto new_appdata = utils::plutonium::get_install_path();
		const auto old_appdata = utils::plutonium::get_regular_install_path();

		auto relative_paths = paths; // intentional copy

		for (const auto& relative : relative_paths)
		{
			try
			{
				copy_if_missing(old_appdata, new_appdata, relative);
			}
			catch ([[maybe_unused]] const std::filesystem::filesystem_error& e)
			{
				printf("Could not copy \"%s\": %s\n", relative.generic_string().c_str(), e.what());
			}
		}
		return true;
	}
}
