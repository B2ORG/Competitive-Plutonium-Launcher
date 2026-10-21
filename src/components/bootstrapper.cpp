#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "config.hpp"

#include <utils/plutonium.hpp>

namespace components::bootstrapper
{
	void restore_name()
	{
		const auto working_dir = utils::plutonium::get_appdata_path() / "bin";
		const auto path = working_dir / "BlackOps.exe";
		const auto new_path = working_dir / "plutonium-bootstrapper-win32.exe";

		if (std::filesystem::exists(path))
		{
			std::filesystem::rename(path, new_path);
		}
	}

	void rename()
	{
		const auto working_dir = utils::plutonium::get_appdata_path() / "bin";
		const auto path = working_dir / "plutonium-bootstrapper-win32.exe";
		const auto new_path = working_dir / "BlackOps.exe";

		if (std::filesystem::exists(path))
		{
			std::filesystem::rename(path, new_path);
		}
	}
}
