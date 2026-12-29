#pragma once

namespace tools_list
{
#ifdef CPL_MANIFEST_TOOLS
	inline constexpr auto panel_width = 400.0f;
	bool confirm_play(bool requested, bool enabled);
#else
	inline constexpr auto panel_width = 360.0f;
#endif

	struct button_colors
	{
		ImU32 normal;
		ImU32 hovered;
	};

	void draw(ImVec2 pos, float height);
}
