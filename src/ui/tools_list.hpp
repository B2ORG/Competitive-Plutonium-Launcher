#pragma once

namespace tools_list
{
	inline constexpr auto panel_width = 360.0f;

	struct button_colors
	{
		ImU32 normal;
		ImU32 hovered;
	};

	void draw(ImVec2 pos, float height);
}
