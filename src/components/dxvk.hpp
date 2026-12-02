#pragma once

namespace overlay
{
	class progress;
}

namespace dxvk
{
	// Returns a launch warning, or an empty string when no warning is needed.
	std::string sync(const config::game_settings& settings, bool legacy, bool online,
		const overlay::progress& progress);
}
