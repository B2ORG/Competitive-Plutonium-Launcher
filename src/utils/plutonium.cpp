#include <std_include.hpp>

#include "finally.hpp"

namespace utils::plutonium
{
	namespace
	{
		std::filesystem::path get_local_appdata()
		{
			static const auto appdata_path = []
			{
				PWSTR path;
				if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)))
				{
					throw std::runtime_error("Failed to read APPDATA path!");
				}

				auto _ = utils::finally([&path]
				{
					CoTaskMemFree(path);
				});

				static auto appdata = std::filesystem::path(path);
				return appdata;
			}();

			return appdata_path;
		}
	}

	std::filesystem::path get_appdata_path(bool legacy_folder)
	{
		return get_local_appdata() / (legacy_folder ? "Plutonium" : "Plutonium-oldstable");
	}
}
