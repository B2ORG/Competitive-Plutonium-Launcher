#pragma once

namespace overlay
{
	class progress;
}

namespace dxvk
{
	// Branches offered in game settings. An empty branch means DXVK is not installed.
	inline constexpr std::array<std::string_view, 2> branches{ "3.x", "1.x" };

	// Installs, updates or removes d3d9.dll for one game right now. Without `check_updates`, an
	// installed DLL of the selected branch is kept as is and GitHub isn't asked (used before each launch).
	// Returns a warning, or an empty string when no warning is needed.
	std::string sync(const config::game_settings& settings, bool online,
		const overlay::progress& progress, bool check_updates = true);

	// Launcher start: queue every game that has DXVK selected or a DLL to clean up.
	void queue_startup();

	// After settings are saved: queue games whose DXVK branch or game folder changed.
	void on_settings_saved();

	// Called every frame. Runs queued games once no other task is running.
	void run_queued();
}
