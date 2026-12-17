#include <std_include.hpp>

#include "tools_list.hpp"
#include "text_fit.hpp"
#include "title_bar.hpp"
#include "popup.hpp"
#include "components/localization.hpp"
#include "components/tools.hpp"

#include <utils/imgui/draw.hpp>

namespace tools_list
{
	namespace
	{
		constexpr auto panel_padding = 20.0f;
		constexpr auto panel_rounding = 8.0f;
		constexpr auto header_height = 44.0f;

		constexpr auto min_row_height = 78.0f;
		constexpr auto desc_top_offset = 42.0f;
		constexpr auto desc_bottom_padding = 14.0f;

		constexpr auto button_width = 110.0f;
		constexpr auto button_height = 30.0f;
		// second button under the first one
		constexpr auto button_step = button_height + 6.0f;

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

		bool draw_action_button(const char* id, const ImVec2 pos, const std::string_view label,
			const button_colors& colors, const bool enabled)
		{
			ImGui::BeginDisabled(!enabled);
			draw::button action_button(id, { button_width, button_height });
			const auto item = action_button.place(pos);
			ImGui::EndDisabled();

			// ImGui's disabled state only blocks input here, the colors are drawn by hand
			const auto hovered = enabled && item.hovered;
			auto color = hovered ? colors.hovered : colors.normal;
			if (!enabled)
			{
				color = (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 70);
			}
			draw::rect_filled(item.min, item.max, color, 5.0f);

			text_fit::draw_line_centered(fonts::font_type::bold, 15.0f,
				item.min.x + 6.0f, (item.min.y + item.max.y) * 0.5f, button_width - 12.0f,
				enabled ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 110), label);

			return enabled && item.clicked;
		}

		void draw_status_text(const std::string_view text, const float right, const float mid_y, const ImU32 color)
		{
			text_fit::draw_line_right_centered_y(fonts::font_type::bold, 15.0f, right, mid_y,
				button_width, color, text);
		}

		struct row_layout
		{
			text_fit::fitted_line name;
			text_fit::wrapped_text description;
			float height = min_row_height;
		};

		bool has_second_button(const tools::tool_info& info, const bool busy)
		{
			if (busy && info.wanted != info.installed)
			{
				return false;
			}

			const auto has_update = info.status == tools::state::update_available;
			const auto needs_repair = info.status == tools::state::repair_available;
			return info.wanted ? !info.installed || has_update || needs_repair : info.installed;
		}

		row_layout measure_row(const tools::tool_info& info, const float width, const bool busy)
		{
			const auto& tool = *info.def;
			const auto right_offset = width - 5.0f;
			const auto button_left_offset = right_offset - button_width;
			const auto name_max_width = std::max(1.0f, button_left_offset - 8.0f);
			const auto desc_max_width = std::max(1.0f,
				has_second_button(info, busy) ? button_left_offset - 8.0f : right_offset);

			row_layout layout{};
			layout.name = text_fit::fit_line(fonts::font_type::bold, 18.0f, tool.name, name_max_width, 13.0f);
			layout.description = text_fit::measure_wrapped(fonts::font_type::bold, 15.0f,
				localization::get(tool.description), desc_max_width, 3, 12.0f);
			layout.height = std::max(min_row_height,
				std::ceil(desc_top_offset + layout.description.height + desc_bottom_padding));
			return layout;
		}

		void draw_row(const tools::tool_info& info, const row_layout& layout, const ImVec2 pos,
			const float width, const bool busy)
		{
			const auto& tool = *info.def;
			const auto right = pos.x + width - 5.0f;
			const auto name_y = pos.y + 23.0f;
			const auto description_color = tool.mandatory ? IM_COL32(255, 190, 90, 255) : grey;

			const auto has_update = info.status == tools::state::update_available;
			const auto needs_repair = info.status == tools::state::repair_available;
			const auto loading = info.status == tools::state::loading;
			const auto unavailable = info.status == tools::state::unavailable;
			const auto enabled = !busy;
			const ImVec2 button_pos{ right - button_width, name_y - button_height * 0.5f };
			const ImVec2 second_pos{ button_pos.x, button_pos.y + button_step };

			using localization::entry;

			const ImVec2 desc_pos{ pos.x, pos.y + desc_top_offset };
			text_fit::draw_wrapped(fonts::font_type::bold, layout.description, desc_pos, description_color);
			text_fit::tooltip_if_truncated(layout.description.truncated, desc_pos,
				{ desc_pos.x + layout.description.width, desc_pos.y + layout.description.height },
				localization::get(tool.description));

			draw::text_centered_y(fonts::font_type::bold, layout.name.font_size, pos.x, name_y,
				IM_COL32_WHITE, layout.name.text);
			text_fit::tooltip_if_truncated(layout.name.truncated,
				{ pos.x, name_y - layout.name.font_size * 0.5f },
				{ pos.x + layout.name.size.x, name_y + layout.name.font_size * 0.5f },
				tool.name);

			// a running install or removal shows what it is doing instead of buttons
			if (busy && info.wanted != info.installed)
			{
				draw_status_text(localization::get(info.wanted ? entry::tools_list_installing : entry::tools_list_removing),
					right, name_y, grey);
				return;
			}

			if (!info.installed)
			{
				if (loading)
				{
					draw_status_text(localization::get(entry::tools_list_checking), right, name_y, grey);
				}
				else if (unavailable)
				{
					draw_status_text(localization::get(entry::tools_list_unavailable), right, name_y, grey);
				}
				// wanted but missing means the last install failed
				else if (draw_action_button("##install", button_pos,
					localization::get(info.wanted ? entry::tools_list_retry : entry::tools_list_install),
					download_colors, enabled))
				{
					tools::set_wanted(tool, true);
				}

				if (info.wanted && draw_action_button("##uninstall", second_pos,
					localization::get(entry::tools_list_uninstall), uninstall_colors, enabled))
				{
					tools::set_wanted(tool, false);
				}
				return;
			}

			if (!info.wanted)
			{
				// the last removal failed (files in use): retry it, or keep the tool after all
				if (draw_action_button("##install", button_pos,
					localization::get(entry::tools_list_install), download_colors, enabled))
				{
					tools::set_wanted(tool, true);
				}
				if (draw_action_button("##uninstall", second_pos,
					localization::get(entry::tools_list_uninstall), uninstall_colors, enabled))
				{
					tools::set_wanted(tool, false);
				}
				return;
			}

			if (has_update || needs_repair)
			{
				if (draw_action_button("##refresh", button_pos,
					localization::get(has_update ? entry::tools_list_update : entry::tools_list_repair),
					has_update ? update_colors : repair_colors, enabled))
				{
					tools::set_wanted(tool, true);
				}
			}
			if (draw_action_button("##uninstall", has_update || needs_repair ? second_pos : button_pos,
				localization::get(entry::tools_list_uninstall), uninstall_colors, enabled))
			{
				tools::set_wanted(tool, false);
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

		const auto busy = overlay::busy() || overlay::busy(overlay::task_slot::background);
		const auto max_view_height = std::max(min_row_height,
			height - header_height - panel_padding * 0.5f);

		const auto measure_all = [&](const float width)
		{
			std::vector<row_layout> measured;
			measured.reserve(tools.size());
			auto total = 0.0f;
			for (const auto& info : tools)
			{
				measured.push_back(measure_row(info, width, busy));
				total += measured.back().height;
			}
			return std::pair{ std::move(measured), total };
		};

		auto content_width = panel_width - panel_padding * 2.0f;
		auto [layouts, rows_height] = measure_all(content_width);
		const auto scrollable = rows_height > max_view_height;
		if (scrollable)
		{
			content_width -= scrollbar_width + scrollbar_gap;
			std::tie(layouts, rows_height) = measure_all(content_width);
		}

		const auto view_height = std::min(rows_height, max_view_height);
		const auto max_scroll = std::max(0.0f, rows_height - view_height);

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

		text_fit::draw_line_centered_y(fonts::font_type::bold, 14.0f,
			min.x + panel_padding, min.y + header_height * 0.5f,
			panel_width - panel_padding * 2.0f, grey,
			localization::get(localization::entry::tools_list_title));

		draw::rect_filled({ min.x + panel_padding, min.y + header_height - 1.0f },
			{ max.x - panel_padding, min.y + header_height }, separator_color);

		// rows are clipped to the visible area (also clips button hit-testing)
		ImGui::PushClipRect(rows_min, rows_max, true);
		ImGui::GetForegroundDrawList()->PushClipRect(rows_min, rows_max, true);
		ImGui::GetBackgroundDrawList()->PushClipRect(rows_min, rows_max, true);

		ImGui::PushID("tools");

		auto row_y = rows_min.y - scroll;
		for (size_t i = 0; i < tools.size(); ++i)
		{
			const auto& layout = layouts[i];
			const ImVec2 row_pos{ min.x + panel_padding, row_y };
			row_y += layout.height;

			// skip rows fully outside the view
			if (row_pos.y + layout.height < rows_min.y || row_pos.y > rows_max.y)
			{
				continue;
			}

			ImGui::PushID(static_cast<int>(i));
			draw_row(tools[i], layout, row_pos, content_width, busy);
			ImGui::PopID();

			// no separator after the last row
			if (i + 1 < tools.size())
			{
				draw::rect_filled({ row_pos.x, row_pos.y + layout.height - 1.0f },
					{ row_pos.x + content_width, row_pos.y + layout.height }, separator_color);
			}
		}

		ImGui::PopID();

		ImGui::GetBackgroundDrawList()->PopClipRect();
		ImGui::GetForegroundDrawList()->PopClipRect();
		ImGui::PopClipRect();
	}
}
