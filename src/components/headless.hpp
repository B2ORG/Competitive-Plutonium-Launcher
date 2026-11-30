#pragma once

namespace headless
{
	// updates everything the game needs without opening a window, used by the steam shortcuts
	int run(const std::string& game_id);
}
