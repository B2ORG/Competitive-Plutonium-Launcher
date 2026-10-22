#pragma once

namespace game_list
{
	struct game_button
	{
		bool clicked;
		bool hovered;
		ImVec2 min;
		ImVec2 max;
	};

	extern const float sidebar_width;
	extern size_t selected_game_id;

	void draw();
}
