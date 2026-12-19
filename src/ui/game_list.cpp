#include <std_include.hpp>

#include "game_list.hpp"
#include "game_page.hpp"
#include "title_bar.hpp"
#include "resource.hpp"
#include "components/localization.hpp"
#include "components/updater.hpp"

#include <utils/imgui/draw.hpp>

namespace game_list
{
	const float sidebar_width = 75.0f;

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

		draw::button::result place_button(const std::string& id, const float y)
		{
			const auto origin = ImGui::GetWindowPos();
			const auto x = origin.x + (sidebar_width - icon_size) * 0.5f;

			ImGui::PushID(id.c_str());
			const auto item = icon_button.place({ x, origin.y + y });
			ImGui::PopID();

			return item;
		}

		void draw_icon(const launcher::game* game, const ImVec2& min)
		{
			draw::image_rounded(images::get(game->icon_id, static_cast<int>(icon_size)),
				min, { icon_size, icon_size }, icon_rounding, IM_COL32_WHITE);
		}

		void draw_outline(const launcher::game* game, const ImVec2& min, const ImVec2& max,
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
				? game->color
				: IM_COL32(255, 255, 255, 80);

			draw::rect(outline_min, outline_max, color,
				2.0f, icon_rounding + outline_gap);
		}

		void draw_tooltip(const launcher::game* game)
		{
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 10.0f, 8.0f });
			ImGui::SetTooltip("%s", game->name.c_str());
			ImGui::PopStyleVar();
		}

		void draw_separator(const float y)
		{
			const auto origin = ImGui::GetWindowPos();
			constexpr auto color = IM_COL32(255, 255, 255, 55);
			constexpr auto width = 25.0f;

			const auto line_y = std::floor(origin.y + y + icon_size
				+ outline_gap + icon_spacing * 0.5f);
			const auto line_x = origin.x +
				std::floor((sidebar_width - width) * 0.5f);

			draw::rect_filled({ line_x, line_y },
				{ line_x + width, line_y + 1.0f }, color);
		}

		void draw_revision()
		{
			const auto revision = updater::pluto::revision();
			if (!revision)
			{
				return;
			}

			constexpr auto font_size = 13.0f;
			constexpr auto bottom_padding = 12.0f;

			const auto text = std::format("r{}", revision);
			const auto size = draw::text_size(fonts::font_type::regular, font_size, text);
			const auto origin = ImGui::GetWindowPos();
			const ImVec2 pos{ std::floor(origin.x + (sidebar_width - size.x) * 0.5f),
				std::floor(origin.y + ImGui::GetWindowHeight() - bottom_padding - size.y) };

			draw::text(fonts::font_type::regular, font_size, pos, IM_COL32(150, 150, 150, 255), text);

			if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(pos, { pos.x + size.x, pos.y + size.y }))
			{
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 10.0f, 8.0f });
				ImGui::SetTooltip("%s", localization::c_str(localization::entry::game_list_plutonium_revision_tooltip));
				ImGui::PopStyleVar();
			}
		}
	}

	void draw()
	{
		draw_background();

		constexpr auto padding = 16.0f;
		auto y = title_bar::title_bar_height + padding;

		auto supported_games = launcher::get()->get_supported_games();
		for (const auto& game : supported_games)
		{
			const auto button = place_button(game->id, y);
			const auto selected = launcher::get()->current_game_ == game;

			if (button.clicked)
			{
				launcher::get()->current_game_ = game;
				config::info.last_game = game->id;
			}

			draw_icon(game, button.min);
			draw_outline(game, button.min, button.max, button.hovered, selected);

			if (button.hovered)
			{
				draw_tooltip(game);
			}

			if (game != supported_games.back())
			{
				draw_separator(y);
			}

			y += icon_size + outline_gap * 2.0f + icon_spacing;
		}

		draw_revision();
	}
}
