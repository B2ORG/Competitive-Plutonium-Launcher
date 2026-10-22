#include <std_include.hpp>

#include "game_list.hpp"
#include "title_bar.hpp"
#include "resource.hpp"

#include <utils/imgui/draw.hpp>
#include <utils/imgui/anim.hpp>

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

		std::vector<anim::state> anims;

		void init_anims()
		{
			if (anims.size() == games::game_list.size())
			{
				return;
			}

			anims.assign(games::game_list.size(), {});

			// the starting selection shouldn't fade in
			if (selected_game_id < anims.size())
			{
				anims[selected_game_id].select = 1.0f;
			}
		}

		void draw_background()
		{
			const auto origin = ImGui::GetWindowPos();
			const auto color = IM_COL32(17, 24, 38, 255);
			const auto top = origin.y + title_bar::title_bar_height;
			const auto bottom = origin.y + ImGui::GetWindowHeight();

			// background
			draw::rect_filled({ origin.x, top }, { origin.x + sidebar_width, bottom }, color);

			// border
			draw::rect_filled(
				{ origin.x + sidebar_width - 1.0f, top },
				{ origin.x + sidebar_width, bottom },
				title_bar::border_color);
		}

		game_button place_button(const size_t index, const float y)
		{
			ImGui::SetCursorPos({ std::floor((sidebar_width - icon_size) * 0.5f), y });

			ImGui::PushID(static_cast<int>(index));
			const bool clicked = ImGui::InvisibleButton("##icon", { icon_size, icon_size });
			ImGui::PopID();

			return { clicked, ImGui::IsItemHovered(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
		}

		void draw_icon(const games::game& g, const ImVec2 min, const anim::fade& f)
		{
			const auto opacity = std::lerp(std::lerp(0.75f, 0.85f, f.hover), 1.0f, f.select);

			draw::image_rounded(images::get(g.icon_id, static_cast<int>(icon_size)),
				min, { icon_size, icon_size }, icon_rounding,
				draw::scale_alpha(IM_COL32_WHITE, opacity));
		}

		void draw_outline(const games::game& g, const ImVec2 min, const ImVec2 max, const anim::fade& f)
		{
			const auto outline_min = ImVec2{ min.x - outline_gap, min.y - outline_gap };
			const auto outline_max = ImVec2{ max.x + outline_gap, max.y + outline_gap };

			const auto hover_color = IM_COL32(255, 255, 255, 80);
			const auto hover_alpha = f.hover * (1.0f - f.select);
			const auto rounding = icon_rounding + outline_gap;
			const auto thickness = 2.0f;

			if (hover_alpha > 0.0f)
			{
				draw::rect(outline_min, outline_max,
					draw::scale_alpha(hover_color, hover_alpha), thickness, rounding);
			}

			if (f.select > 0.0f)
			{
				draw::rect(outline_min, outline_max,
					draw::scale_alpha(g.color, f.select), thickness, rounding);
			}
		}

		void draw_tooltip(const games::game& g)
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 10.0f, 8.0f });

			ImGui::SetTooltip("%s", g.name.c_str());
			ImGui::PopStyleVar();
		}

		void draw_separator(const float y)
		{
			const auto origin = ImGui::GetWindowPos();

			const auto width = 25.0f;
			const auto color = IM_COL32(255, 255, 255, 55);

			const auto line_y = std::floor(origin.y + y + icon_size + outline_gap + icon_spacing * 0.5f);
			const auto line_x = origin.x + std::floor((sidebar_width - width) * 0.5f);

			draw::rect_filled(
				{ line_x, line_y },
				{ line_x + width, line_y + 1.0f },
				color);
		}
	}

	void draw()
	{
		const auto seconds = 0.15f;
		const auto step = ImGui::GetIO().DeltaTime / seconds;

		init_anims();
		draw_background();

		const auto padding = 16.0f;
		auto y = title_bar::title_bar_height + padding;

		for (size_t i = 0; i < games::game_list.size(); ++i)
		{
			const auto& g = games::game_list[i];
			const auto item = place_button(i, y);

			if (item.clicked)
			{
				selected_game_id = i;
				config::info.last_played_id = i;
			}

			const auto f = anim::advance(anims[i], item.hovered, selected_game_id == i, step);

			draw_icon(g, item.min, f);
			draw_outline(g, item.min, item.max, f);

			if (item.hovered)
			{
				draw_tooltip(g);
			}

			// no separator after the last game
			if (i + 1 < games::game_list.size())
			{
				draw_separator(y);
			}

			y += icon_size + outline_gap * 2.0f + icon_spacing;
		}
	}
}
