#pragma once

namespace steam_shortcuts
{
	void sync();
	// points the link the shortcuts use to find a moved launcher at this exe, if it exists
	void refresh_launcher_link();
	void retry_pending();
	bool can_restart_steam();
	void restart_steam(HWND owner);
	const std::string& status();
}
