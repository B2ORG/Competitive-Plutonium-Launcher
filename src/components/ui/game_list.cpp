
#include <std_include.hpp>

#include "game_list.hpp"
#include "game_page.hpp"
#include "title_bar.hpp"
#include "resource.hpp"

#include <utils/imgui/draw.hpp>

namespace game_list
{
	const float sidebar_width = 75.0f;
	size_t selected_game_id = 0;

	namespace
	{
		constexpr auto icon_size = 48.0f;
		constexpr auto icon_spacing = 14.0f;
		constexpr auto outline_gap = 3.5f;
		constexpr auto icon_rounding = 8.0f;

		draw::button icon_button("##icon", { icon_size, icon_size });

		void draw_background()
		{
			const auto origin = ImGui::GetWindowPos();
			const auto color = IM_COL32(17, 24, 38, 255);
			const auto top = origin.y + title_bar::title_bar_height;
			const auto bottom = origin.y + ImGui::GetWindowHeight();

			// background
			draw::rect_filled({ origin.x, top },
				{ origin.x + sidebar_width, bottom }, color);

			// border
			draw::rect_filled({ origin.x + sidebar_width - 1.0f, top },
				{ origin.x + sidebar_width, bottom }, title_bar::border_color);
		}

		draw::button::result place_button(const size_t index, const float y)
		{
			const auto origin = ImGui::GetWindowPos();
			const auto x = origin.x + (sidebar_width - icon_size) * 0.5f;

			ImGui::PushID(static_cast<int>(index));
			const auto item = icon_button.place({ x, origin.y + y });
			ImGui::PopID();

			return item;
		}

		void draw_icon(const games::game& g, const ImVec2& min)
		{
			draw::image_rounded(images::get(g.icon_id, static_cast<int>(icon_size)),
				min, { icon_size, icon_size }, icon_rounding, IM_COL32_WHITE);
		}

		void draw_outline(const games::game& g, const ImVec2& min, const ImVec2& max,
			const bool hovered, const bool selected)
		{
			if (!hovered && !selected)
			{
				return;
			}

			const auto outline_min = ImVec2{
				min.x - outline_gap,
				min.y - outline_gap
			};

			const auto outline_max = ImVec2{
				max.x + outline_gap,
				max.y + outline_gap
			};

			const auto color = selected
				? g.color
				: IM_COL32(255, 255, 255, 80);

			draw::rect(outline_min, outline_max, color,
				2.0f, icon_rounding + outline_gap);
		}

		void draw_tooltip(const games::game& g)
		{
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 10.0f, 8.0f });
			ImGui::SetTooltip("%s", g.name.c_str());
			ImGui::PopStyleVar();
		}

		void draw_separator(const float y)
		{
			const auto origin = ImGui::GetWindowPos();

			constexpr auto width = 25.0f;
			constexpr auto color = IM_COL32(255, 255, 255, 55);

			const auto line_y = std::floor(origin.y + y + icon_size
				+ outline_gap + icon_spacing * 0.5f);
			const auto line_x = origin.x +
				std::floor((sidebar_width - width) * 0.5f);

			draw::rect_filled({ line_x, line_y },
				{ line_x + width, line_y + 1.0f }, color);
		}
	}

	void draw()
	{
		draw_background();

		constexpr auto padding = 16.0f;
		auto y = title_bar::title_bar_height + padding;

		for (size_t i = 0; i < games::game_list.size(); ++i)
		{
			auto& g = games::game_list[i];
			const auto item = place_button(i, y);
			const auto selected = selected_game_id == i;

			if (item.clicked)
			{
				selected_game_id = i;
				game_page::current_game = &g;
				config::info.last_played_id = i;
			}

			draw_icon(g, item.min);
			draw_outline(g, item.min, item.max, item.hovered, selected);

			if (item.hovered)
			{
				draw_tooltip(g);
			}

			if (i + 1 < games::game_list.size())
			{
				draw_separator(y);
			}

			y += icon_size + outline_gap * 2.0f + icon_spacing;
		}
	}
}
