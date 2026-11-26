#pragma once

namespace steam_shortcuts
{
	void sync();
	void retry_pending();
	bool can_restart_steam();
	void restart_steam(HWND owner);
	const std::string& status();
}
