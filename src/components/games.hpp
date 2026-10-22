#pragma once

#include "resource.hpp"

namespace games
{
	struct game
	{
		std::string id, name, pluto_id;
		int icon_id;
		ImU32 color;
		std::string vanilla_binary_name; // for compatibility mode
	};

	static std::vector<games::game> game_list{
		{
			"t4", "World at War (T4)", "t4sp",
			IDR_WAW_ICON,
			IM_COL32(146, 196, 252, 255), // smurfs
			"CoDWaW.exe"
		},
		{
			"t5", "Black Ops (T5)", "t5sp",
			IDR_BO1_ICON,
			IM_COL32(59, 130, 246, 255), // doc hudson
			"BlackOps.exe"
		},
		{
			"t6", "Black Ops II (T6)", "t6zm",
			IDR_BO2_ICON,
			IM_COL32(249, 115, 22, 255), // garfield
			"t6zm.exe"
		},
	};
}
