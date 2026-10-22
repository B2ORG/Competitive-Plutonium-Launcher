#pragma once

#include "fonts.hpp"
#include "images.hpp"

namespace draw
{
	void line(ImVec2 from, ImVec2 to, ImU32 color, float thickness = 1.0f);
	void rect(ImVec2 min, ImVec2 max, ImU32 color, float thickness = 1.0f, float rounding = 0.0f);
	void rect_filled(ImVec2 min, ImVec2 max, ImU32 color, float rounding = 0.0f);

	void text(const fonts::font_type font, const float size, const ImVec2 pos,
		const ImU32 color, const std::string_view str);

	void text_centered_y(const fonts::font_type font, const float size, const float x, const float center_y,
		const ImU32 color, const std::string_view str);

	ImVec2 text_size(const fonts::font_type font, const float size, const std::string_view str);

	void image(const images::texture_t& tex, ImVec2 pos, ImVec2 size, ImU32 tint = IM_COL32_WHITE);
	void image_rounded(const images::texture_t& tex, ImVec2 pos, ImVec2 size, float rounding, ImU32 tint = IM_COL32_WHITE);
	ImVec2 image_height(const images::texture_t& tex, ImVec2 pos, float height, ImU32 tint = IM_COL32_WHITE);

	float approach(const float current, const float target, const float step);
	float ease(const float t);
	ImU32 scale_alpha(const ImU32 color, const float factor);
}
