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

	std::filesystem::path get_steamapps_common()
	{
		static std::filesystem::path install_path = get_install_path();
		return install_path / "steamapps" / "common";
	}
}
