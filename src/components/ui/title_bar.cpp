#include <std_include.hpp>

#include "title_bar.hpp"
#include "components/window.hpp"

#include "resource.hpp"

#include <utils/imgui/draw.hpp>

namespace title_bar
{
	const float title_bar_height = 45.0f;

	namespace
	{
		constexpr auto button_width = 45.0f;

		constexpr auto bar_color = IM_COL32(17, 24, 38, 255);
		constexpr auto hover_color = IM_COL32(255, 255, 255, 25);
		constexpr auto close_hover_color = IM_COL32(232, 17, 35, 255);
		constexpr auto icon_color = IM_COL32(255, 255, 255, 255);

		constexpr auto logo_height = 29.0f;
		constexpr auto title_text_size = 16.0f;
		constexpr auto separator_color = IM_COL32(255, 255, 255, 115);

		bool corner_button(const char* id, const float x, const bool is_close, ImVec2& center)
		{
			ImGui::SetCursorPos({ x, 0.0f });
			const bool clicked = ImGui::InvisibleButton(id, { button_width, title_bar_height });

			const auto min = ImGui::GetItemRectMin();
			const auto max = ImGui::GetItemRectMax();

			// a nice lil hover effect
			// TODO: made the rect fade in
			if (ImGui::IsItemHovered())
			{
				draw::rect_filled(min, max, is_close ? close_hover_color : hover_color);
			}

			center = { std::floor((min.x + max.x) * 0.5f) + 0.5f,
				std::floor((min.y + max.y) * 0.5f) + 0.5f };
			return clicked;
		}

		void draw_logo(const ImVec2& origin)
		{
			auto x = origin.x + 12.0f;
			const float mid_y = origin.y + title_bar_height * 0.5f;

			// logo
			const auto logo_size = draw::image_height(images::get(IDR_LOGO, static_cast<int>(logo_height)),
				{ x, mid_y - logo_height * 0.5f }, logo_height);
			if (logo_size.x > 0.0f)
			{
				x += logo_size.x + 8.0f;
			}

			// "| COMPETITIVE"
			const float sep_x = std::floor(x) + 1.0f;
			constexpr float sep_half = 9.0f;
			draw::line({ sep_x, std::round(mid_y - sep_half) },
				{ sep_x, std::round(mid_y + sep_half) }, separator_color);
			x += 8.0f;

			draw::text_centered_y(fonts::font_type::bold, title_text_size,
				x, mid_y, icon_color, "COMPETITIVE LAUNCHER");
		}

		void draw_top_buttons(float win_width)
		{
			const float buttons_x = win_width - button_width * 2.0f;
			ImVec2 c{};

			// _ button
			if (corner_button("##min", buttons_x, false, c))
			{
				window::minimize();
			}
			draw::line({ c.x - 5, c.y }, { c.x + 5, c.y }, icon_color);

			// X button
			if (corner_button("##close", buttons_x + button_width, true, c))
			{
				window::close();
			}
			draw::line({ c.x - 5, c.y - 5 }, { c.x + 5, c.y + 5 }, icon_color);
			draw::line({ c.x - 5, c.y + 5 }, { c.x + 5, c.y - 5 }, icon_color);
		}
	}

	void draw()
	{
		const auto origin = ImGui::GetWindowPos();
		const auto win_width = ImGui::GetWindowWidth();

		// background
		draw::rect_filled(origin, { origin.x + win_width, origin.y + title_bar_height }, bar_color);

		draw_logo(origin);
		draw_top_buttons(win_width);

		// make this draggable
		const float drag_width = win_width - button_width * 2.0f;
		window::set_draggable_region(static_cast<int>(title_bar_height), static_cast<int>(drag_width));
	}
}
