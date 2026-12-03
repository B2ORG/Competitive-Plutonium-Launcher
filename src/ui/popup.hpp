#pragma once

#include <utils/imgui/fonts.hpp>

// Look and controls shared by the launcher's popups (settings, profiles, name prompt)
namespace popup
{
	constexpr auto width = 580.0f;
	constexpr auto padding = 28.0f;
	constexpr auto header_height = 72.0f;
	constexpr auto content_width = width - padding * 2.0f;

	constexpr auto control_height = 36.0f;
	constexpr auto control_rounding = 6.0f;

	constexpr auto scrollbar_size = 8.0f;
	constexpr auto scrollbar_gap = 6.0f;

	constexpr auto overlay_color = IM_COL32(0, 0, 0, 150);
	constexpr auto background_color = IM_COL32(17, 24, 38, 255);
	constexpr auto separator_color = IM_COL32(255, 255, 255, 25);
	constexpr auto grey = IM_COL32(150, 150, 150, 255);
	constexpr auto amber = IM_COL32(251, 191, 36, 255);
	constexpr auto accent = IM_COL32(59, 130, 246, 255);

	struct button_style
	{
		ImU32 normal, hovered;
	};

	constexpr button_style neutral{ IM_COL32(255, 255, 255, 35), IM_COL32(255, 255, 255, 60) };
	constexpr button_style primary{ IM_COL32(59, 130, 246, 200), IM_COL32(88, 152, 255, 255) };
	constexpr button_style danger{ IM_COL32(200, 60, 60, 200), IM_COL32(230, 80, 80, 255) };

	enum class icon { none, rename, remove, add };

	// Labels are upper case, like every other launcher button.
	bool button(const char* id, ImVec2 pos, float button_width, std::string_view label,
		const button_style& style = neutral, bool enabled = true, icon leading = icon::none);

	// Square button with an icon, quiet until hovered.
	bool icon_button(const char* id, ImVec2 pos, icon kind, const char* tooltip,
		const button_style& hover_style, bool enabled = true);

	// Text field look, around ImGui::InputText calls.
	void push_field_style();
	void pop_field_style();

	// Scrollbar look, around the BeginChild of a scrolling list.
	void push_scrollbar_style();
	void pop_scrollbar_style();

	// Background and border of the popup panel.
	void frame(ImVec2 min, ImVec2 max);

	// Title, optional subtitle, separator and close button. Returns true when close was clicked.
	bool header(ImVec2 popup_min, std::string_view title, std::string_view subtitle,
		ImU32 title_color = IM_COL32_WHITE);

	// Shortens text with "..." to fit, keeping whole UTF-8 characters.
	std::string fit_text(fonts::font_type font, float size, const std::string& text, float max_width);

	// One line of footer text. When it doesn't fit, it's shortened and the full text shows on hover.
	void message(float x, float center_y, float max_width, ImU32 color, const std::string& text);
}
