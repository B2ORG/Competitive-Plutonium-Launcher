#include <std_include.hpp>

#include "tools_list.hpp"
#include "title_bar.hpp"
#include "components/tools.hpp"

#include <utils/imgui/draw.hpp>

namespace tools_list
{
	namespace
	{
		constexpr auto panel_padding = 20.0f;
		constexpr auto panel_rounding = 8.0f;
		constexpr auto header_height = 44.0f;

		constexpr auto row_height = 78.0f;
		constexpr auto row_width = panel_width - panel_padding * 2.0f;

		constexpr auto button_width = 110.0f;
		constexpr auto button_height = 30.0f;

		constexpr auto panel_color = IM_COL32(17, 24, 38, 215);
		constexpr auto separator_color = IM_COL32(255, 255, 255, 25);
		constexpr auto grey = IM_COL32(150, 150, 150, 255);

		constexpr button_colors download_colors{ IM_COL32(34, 160, 90, 200), IM_COL32(46, 190, 108, 255) };
		constexpr button_colors uninstall_colors{ IM_COL32(200, 60, 60, 200), IM_COL32(230, 80, 80, 255) };
		constexpr button_colors update_colors{ IM_COL32(59, 130, 246, 200), IM_COL32(88, 152, 255, 255) };
		constexpr button_colors repair_colors{ IM_COL32(230, 150, 30, 200), IM_COL32(250, 175, 55, 255) };

		constexpr auto scrollbar_width = 6.0f;
		constexpr auto scrollbar_gap = 8.0f;
		constexpr auto scrollbar_min_thumb = 24.0f;
		constexpr auto scroll_speed = 40.0f;

		constexpr auto scrollbar_track_color = IM_COL32(255, 255, 255, 18);
		constexpr auto scrollbar_thumb_color = IM_COL32(255, 255, 255, 70);
		constexpr auto scrollbar_thumb_hovered_color = IM_COL32(255, 255, 255, 120);

		bool draw_action_button(const char* id, const ImVec2 pos, const std::string& label,
			const button_colors& colors)
		{
			draw::button action_button(id, { button_width, button_height });
			const auto item = action_button.place(pos);

			draw::rect_filled(item.min, item.max, item.hovered ? colors.hovered : colors.normal, 5.0f);

			const auto text = draw::text_size(fonts::font_type::bold, 14.0f, label);
			draw::text_centered_y(fonts::font_type::bold, 15.0f,
				std::floor((item.min.x + item.max.x - text.x) * 0.5f),
				(item.min.y + item.max.y) * 0.5f, IM_COL32_WHITE, label);

			return item.clicked;
		}

		void draw_status_text(const std::string& text, const float right, const float mid_y, const ImU32 color)
		{
			const auto size = draw::text_size(fonts::font_type::bold, 14.0f, text);
			draw::text_centered_y(fonts::font_type::bold, 15.0f, right - size.x, mid_y, color, text);
		}

		void draw_row(const tools::tool_info& info, const ImVec2 pos, const float width)
		{
			const auto& tool = *info.def;
			const auto right = pos.x + width - 5.0f;
			const auto name_y = pos.y + 23.0f;
			auto description_color = IM_COL32(150, 150, 150, 255);

			if (tool.mandatory)
			{
				description_color = IM_COL32(255, 190, 90, 255);
			}

			const auto has_update = info.status == tools::state::update_available;
			const auto needs_repair = info.status == tools::state::repair_available;
			const auto second_button = info.wanted && !tool.mandatory && (!info.installed || has_update || needs_repair);
			const ImVec2 button_pos{ right - button_width, name_y - button_height * 0.5f };
			ImGui::PushClipRect(pos, { second_button ? button_pos.x - 8.0f : right, pos.y + row_height }, true);
			draw::text_centered_y(fonts::font_type::bold, 15.0f, pos.x, pos.y + 52.0f,
				description_color, tool.description);
			ImGui::PopClipRect();

			draw::text_centered_y(fonts::font_type::bold, 18.0f, pos.x, name_y, IM_COL32_WHITE, tool.name);

			if (!info.wanted || !info.installed)
			{
				if (draw_action_button("##install", button_pos, info.wanted ? "RETRY" : "INSTALL", download_colors))
				{
					tools::set_wanted(tool, true);
				}
				if (info.wanted && !tool.mandatory
					&& draw_action_button("##uninstall", { button_pos.x, button_pos.y + 30.0f },
						"UNINSTALL", uninstall_colors))
				{
					tools::set_wanted(tool, false);
				}
				return;
			}

			if (has_update || needs_repair)
			{
				if (draw_action_button("##refresh", button_pos, has_update ? "UPDATE" : "REPAIR",
					has_update ? update_colors : repair_colors))
				{
					tools::set_wanted(tool, true);
				}
			}
			if (!tool.mandatory)
			{
				const auto uninstall_pos = has_update || needs_repair
					? ImVec2{ button_pos.x, button_pos.y + 30.0f } : button_pos;
				if (draw_action_button("##uninstall", uninstall_pos, "UNINSTALL", uninstall_colors))
				{
					tools::set_wanted(tool, false);
				}
			}
			else if (!has_update && !needs_repair)
			{
				draw_status_text("INSTALLED", right, name_y, grey);
			}
		}
	}

	void draw(const ImVec2 pos, const float height)
	{
		const auto game = launcher::get()->current_game_;
		if (!game)
		{
			return;
		}

		const auto tools = tools::get_tools(game->id);
		if (tools.empty())
		{
			return;
		}

		// reset scroll when switching games
		static launcher::game* last_game{};
		static float scroll = 0.0f;
		if (last_game != game)
		{
			last_game = game;
			scroll = 0.0f;
		}

		const auto rows_height = row_height * static_cast<float>(tools.size());

		const auto max_view_height = std::max(row_height,
			height - header_height - panel_padding * 0.5f);
		const auto view_height = std::min(rows_height, max_view_height);
		const auto max_scroll = std::max(0.0f, rows_height - view_height);
		const auto scrollable = max_scroll > 0.0f;

		const auto content_width = panel_width - panel_padding * 2.0f
			- (scrollable ? scrollbar_width + scrollbar_gap : 0.0f);

		const auto min = pos;
		const ImVec2 max{ min.x + panel_width, min.y + header_height + view_height + panel_padding * 0.5f };

		const ImVec2 rows_min{ min.x, min.y + header_height };
		const ImVec2 rows_max{ max.x, rows_min.y + view_height };

		// mouse wheel
		if (scrollable && ImGui::IsMouseHoveringRect(min, max))
		{
			scroll -= ImGui::GetIO().MouseWheel * scroll_speed;
		}

		// scrollbar geometry + dragging
		const ImVec2 track_min{ max.x - panel_padding - scrollbar_width, rows_min.y };
		const ImVec2 track_max{ track_min.x + scrollbar_width, rows_max.y };

		auto thumb_hovered = false;
		if (scrollable)
		{
			const auto thumb_height = std::max(scrollbar_min_thumb,
				view_height * view_height / rows_height);
			const auto travel = view_height - thumb_height;

			// wider invisible hit area so the thin bar is easy to grab
			ImGui::SetCursorScreenPos({ track_min.x - 4.0f, track_min.y });
			ImGui::InvisibleButton("##scrollbar", { scrollbar_width + 8.0f, view_height });

			thumb_hovered = ImGui::IsItemHovered() || ImGui::IsItemActive();

			if (ImGui::IsItemActive() && travel > 0.0f)
			{
				scroll += ImGui::GetIO().MouseDelta.y * (max_scroll / travel);
			}

			scroll = std::clamp(scroll, 0.0f, max_scroll);

			const auto thumb_y = track_min.y + (scroll / max_scroll) * travel;
			const ImVec2 thumb_min{ track_min.x, thumb_y };
			const ImVec2 thumb_max{ track_max.x, thumb_y + thumb_height };

			draw::rect_filled(min, max, panel_color, panel_rounding);
			draw::rect(min, max, title_bar::border_color, 1.0f, panel_rounding);

			draw::rect_filled(track_min, track_max, scrollbar_track_color, scrollbar_width * 0.5f);
			draw::rect_filled(thumb_min, thumb_max,
				thumb_hovered ? scrollbar_thumb_hovered_color : scrollbar_thumb_color,
				scrollbar_width * 0.5f);
		}
		else
		{
			scroll = 0.0f;

			draw::rect_filled(min, max, panel_color, panel_rounding);
			draw::rect(min, max, title_bar::border_color, 1.0f, panel_rounding);
		}

		draw::text_centered_y(fonts::font_type::bold, 14.0f,
			min.x + panel_padding, min.y + header_height * 0.5f, grey, "AVAILABLE TOOLS");

		draw::rect_filled({ min.x + panel_padding, min.y + header_height - 1.0f },
			{ max.x - panel_padding, min.y + header_height }, separator_color);

		// rows are clipped to the visible area (also clips button hit-testing)
		ImGui::PushClipRect(rows_min, rows_max, true);
		ImGui::GetForegroundDrawList()->PushClipRect(rows_min, rows_max, true);
		ImGui::GetBackgroundDrawList()->PushClipRect(rows_min, rows_max, true);

		ImGui::PushID("tools");

		for (size_t i = 0; i < tools.size(); ++i)
		{
			const ImVec2 row_pos{ min.x + panel_padding,
				rows_min.y + row_height * static_cast<float>(i) - scroll };

			// skip rows fully outside the view
			if (row_pos.y + row_height < rows_min.y || row_pos.y > rows_max.y)
			{
				continue;
			}

			ImGui::PushID(static_cast<int>(i));
			ImGui::BeginDisabled(overlay::busy() || overlay::busy(overlay::task_slot::background));
			draw_row(tools[i], row_pos, content_width);
			ImGui::EndDisabled();
			ImGui::PopID();

			// no separator after the last row
			if (i + 1 < tools.size())
			{
				draw::rect_filled({ row_pos.x, row_pos.y + row_height - 1.0f },
					{ row_pos.x + content_width, row_pos.y + row_height }, separator_color);
			}
		}

		ImGui::PopID();

		ImGui::GetBackgroundDrawList()->PopClipRect();
		ImGui::GetForegroundDrawList()->PopClipRect();
		ImGui::PopClipRect();
	}
}
