#include <std_include.hpp>

#include "steam.hpp"

#define STEAM_REGISTRY_PATH "Software\\Valve\\Steam"

namespace utils::steam
{
	std::string get_install_path()
	{
		HKEY hRegKey;
		char SteamPath[MAX_PATH]{};
		if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, STEAM_REGISTRY_PATH, 0, KEY_QUERY_VALUE, &hRegKey) == ERROR_SUCCESS)
		{
			DWORD dwLength = sizeof(SteamPath);
			RegQueryValueExA(hRegKey, "InstallPath", nullptr, nullptr, reinterpret_cast<BYTE*>(SteamPath), &dwLength);
			RegCloseKey(hRegKey);

			return SteamPath;
		}

		return {};
	}

	std::vector<std::filesystem::path> get_library_paths()
	{
		std::vector<std::filesystem::path> libraries;
		const auto install_path = get_install_path();

		if (install_path.empty())
		{
			return libraries;
		}

		libraries.emplace_back(install_path);

		const auto vdf_path =
			std::filesystem::path(install_path) / "steamapps" / "libraryfolders.vdf";

		std::ifstream file(vdf_path);
		std::string line;

		while (std::getline(file, line))
		{
			const auto path_pos = line.find("\"path\"");
			if (path_pos == std::string::npos)
			{
				continue;
			}

			const auto start = line.find('"', path_pos + 6);
			if (start == std::string::npos)
			{
				continue;
			}

			const auto end = line.find('"', start + 1);
			if (end == std::string::npos)
			{
				continue;
			}

			auto path = line.substr(start + 1, end - start - 1);

			for (size_t pos = 0;
				(pos = path.find("\\\\", pos)) != std::string::npos;)
			{
				path.replace(pos, 2, "\\");
				++pos;
			}

			std::filesystem::path library(path);

			if (std::filesystem::is_directory(library / "steamapps") &&
				std::find(libraries.begin(), libraries.end(), library) == libraries.end())
			{
				libraries.push_back(std::move(library));
			}
		}

		return libraries;
	}

	std::filesystem::path get_steamapps_common()
	{
		const auto libraries = get_library_paths();

		if (libraries.empty())
		{
			return {};
		}

		// Preserve the original API's behavior for the default library.
		return libraries.front() / "steamapps" / "common";
	}
}
