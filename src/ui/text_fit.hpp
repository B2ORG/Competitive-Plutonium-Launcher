#pragma once

#include <utils/imgui/fonts.hpp>

namespace text_fit
{
	inline constexpr float default_min_scale = 0.72f;
	inline constexpr float default_min_font_size = 10.0f;
	inline constexpr float default_line_height_factor = 1.2f;

	struct fitted_line
	{
		std::string text;
		float font_size = 0.0f;
		ImVec2 size{};
		bool truncated = false;
	};

	struct wrapped_text
	{
		std::vector<std::string> lines;
		float font_size = 0.0f;
		float line_height = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
		bool truncated = false;
	};

	// Truncates text with "..." to fit within max_width, keeping whole UTF-8 code points.
	std::string ellipsis_truncate(fonts::font_type font, float size, std::string_view text, float max_width);

	// Fits single-line text into max_width by smoothly shrinking font size down to min_size
	// (default base_size * default_min_scale, floor default_min_font_size).
	// Falls back to UTF-8-safe "..." truncation only if min_size still exceeds max_width.
	fitted_line fit_line(fonts::font_type font, float base_size, std::string_view text,
		float max_width, float min_size = 0.0f);

	// Draws single-line auto-fitted text at top-left pos.
	fitted_line draw_line(fonts::font_type font, float base_size, ImVec2 pos, float max_width,
		ImU32 color, std::string_view text, float min_size = 0.0f);

	// Draws single-line auto-fitted text left-aligned at x, vertically centered at center_y.
	fitted_line draw_line_centered_y(fonts::font_type font, float base_size, float x, float center_y,
		float max_width, ImU32 color, std::string_view text, float min_size = 0.0f);

	// Draws single-line auto-fitted text centered horizontally within [x, x + max_width] and vertically at center_y.
	fitted_line draw_line_centered(fonts::font_type font, float base_size, float x, float center_y,
		float max_width, ImU32 color, std::string_view text, float min_size = 0.0f);

	// Draws single-line auto-fitted text right-aligned ending at right_x, vertically centered at center_y.
	fitted_line draw_line_right_centered_y(fonts::font_type font, float base_size, float right_x, float center_y,
		float max_width, ImU32 color, std::string_view text, float min_size = 0.0f);

	// Wraps text at word boundaries (UTF-8 safe, respects '\n') up to max_lines (0 = unlimited) within max_width.
	// If any unbreakable word exceeds max_width or wrapped text exceeds max_lines, shrinks font size down to
	// min_size before resorting to UTF-8-safe "..." truncation.
	wrapped_text measure_wrapped(fonts::font_type font, float base_size, std::string_view text,
		float max_width, size_t max_lines = 0, float min_size = 0.0f,
		float line_height_factor = default_line_height_factor);

	// Draws pre-measured wrapped text starting at top-left pos.
	void draw_wrapped(fonts::font_type font, const wrapped_text& layout, ImVec2 pos, ImU32 color);

	// Draws pre-measured wrapped text left-aligned at x, vertically centered around center_y.
	void draw_wrapped_centered_y(fonts::font_type font, const wrapped_text& layout,
		float x, float center_y, ImU32 color);

	// Measures and draws wrapped text starting at top-left pos.
	wrapped_text draw_wrapped(fonts::font_type font, float base_size, ImVec2 pos, float max_width,
		ImU32 color, std::string_view text, size_t max_lines = 0, float min_size = 0.0f,
		float line_height_factor = default_line_height_factor);

	// Shows a wrapped hover tooltip with full_text when truncated is true and the mouse is over [min, max].
	void tooltip_if_truncated(bool truncated, ImVec2 min, ImVec2 max, std::string_view full_text,
		float wrap_width = 360.0f);
}
