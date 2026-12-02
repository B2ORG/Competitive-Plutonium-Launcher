#pragma once

namespace overlay
{
	class progress;
}

namespace dxvk
{
	// Branches offered in game settings. An empty branch means DXVK is not installed.
	inline constexpr std::array<std::string_view, 2> branches{ "3.x", "1.x" };

	// Returns a launch warning, or an empty string when no warning is needed.
	std::string sync(const config::game_settings& settings, bool online,
		const overlay::progress& progress);
}
