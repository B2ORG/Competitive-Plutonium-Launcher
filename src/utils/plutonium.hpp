#pragma once

namespace utils::plutonium
{
	constexpr auto* UPDATER_URL = "https://cdn.plutoniummod.com/updater/prod/info.json";

	std::filesystem::path get_appdata_path();
}
