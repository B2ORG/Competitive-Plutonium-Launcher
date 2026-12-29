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
#ifdef CPL_MANIFEST_TOOLS
		using localization::entry;
		constexpr auto row_height = 56.0f;
#else
		constexpr auto row_height = 78.0f;
		constexpr auto desc_top_offset = 42.0f;
		constexpr auto desc_bottom_padding = 14.0f;
#endif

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
			const button_colors& colors, const bool enabled, const float width = button_width)
		{
			ImGui::BeginDisabled(!enabled);
			draw::button action_button(id, { width, button_height });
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

#ifdef CPL_MANIFEST_TOOLS
			constexpr auto size = 14.0f;
#else
			constexpr auto size = 15.0f;
#endif
			const auto fitted = text_fit::draw_line_centered(fonts::font_type::bold, size,
				item.min.x + 6.0f, (item.min.y + item.max.y) * 0.5f, width - 12.0f,
				enabled ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 110), label);
			text_fit::tooltip_if_truncated(fitted.truncated, item.min, item.max, label);

			return enabled && item.clicked;
		}

		void draw_status_text(const std::string_view text, const float right, const float mid_y, const ImU32 color)
		{
			text_fit::draw_line_right_centered_y(fonts::font_type::bold, 15.0f, right, mid_y,
				button_width, color, text);
		}

#ifdef CPL_MANIFEST_TOOLS
		constexpr auto secondary = IM_COL32(178, 189, 207, 255);
		constexpr auto installed_color = IM_COL32(87, 211, 153, 255);
		constexpr auto tabs_height = 36.0f;
		using listing = std::span<const tools::tool_info>;
		std::string review_project;

		std::string version_label(const std::string& version)
		{
			if (version.empty()) return localization::c_str(entry::patches_unknown);
			const bool date = version.size() == 10 && version[4] == '-' && version[7] == '-';
			return !date && version.front() >= '0' && version.front() <= '9' ? "v" + version : version;
		}

		// Format only while hovered, using the player's time zone and Windows regional settings.
		void timestamp_tooltip(std::string text, const entry label, const std::optional<std::chrono::sys_seconds> when)
		{
			if (when && *when >= std::chrono::sys_seconds{})
			{
				const auto seconds = std::chrono::system_clock::to_time_t(*when);
				std::tm local{};
				if (localtime_s(&local, &seconds) == 0)
				{
					const SYSTEMTIME value{ static_cast<WORD>(local.tm_year + 1900), static_cast<WORD>(local.tm_mon + 1),
						static_cast<WORD>(local.tm_wday), static_cast<WORD>(local.tm_mday), static_cast<WORD>(local.tm_hour),
						static_cast<WORD>(local.tm_min), static_cast<WORD>(local.tm_sec), 0 };
					wchar_t date[128], time[128];
					if (GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &value, nullptr, date, ARRAYSIZE(date))
						&& GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &value, nullptr, time, ARRAYSIZE(time)))
					{
						text += "\n" + localization::format(label, utils::string::to_utf8(date) + " " + utils::string::to_utf8(time));
					}
				}
			}
			ImGui::SetTooltip("%s", text.c_str());
		}

		void spinner(const ImVec2 center, const ImU32 accent)
		{
			auto* list = ImGui::GetWindowDrawList();
			const float angle = static_cast<float>(std::fmod(ImGui::GetTime() * 5.0, 6.283185));
			list->AddCircle(center, 6.0f, separator_color, 24, 2.0f);
			list->PathArcTo(center, 6.0f, angle, angle + 4.1f, 20);
			list->PathStroke(accent, ImDrawFlags_None, 2.0f);
		}

		constexpr float refresh_space = 36.0f;

		void draw_refresh(const float right, const float y, const bool checking, const launcher::game& game)
		{
			const float x = right - 12;
			if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect({ x - 14, y - 14 }, { x + 14, y + 14 }))
			{
				timestamp_tooltip(localization::c_str(entry::patches_refresh), entry::patches_last_refresh,
					tools::last_catalog_refresh(game.id));
			}
			if (checking)
			{
				spinner({ x, y }, game.color);
				return;
			}

			const bool enabled = tools::can_refresh_catalog();
			ImGui::BeginDisabled(!enabled);
			const auto item = draw::button("##refresh_catalog", { 28, 28 }).place({ x - 14, y - 14 });
			ImGui::EndDisabled();
			draw::rect_filled(item.min, item.max, item.hovered ? IM_COL32(52, 64, 87, 255) : IM_COL32(148, 170, 206, 26), 5);
			const auto color = item.hovered ? IM_COL32_WHITE : enabled ? secondary : grey;
			auto* list = ImGui::GetWindowDrawList();
			list->PathArcTo({ x, y }, 6.5f, 0.45f, 5.96f, 24);
			list->PathStroke(color, ImDrawFlags_None, 1.7f);
			const ImVec2 arrow[] = { { x + 1.5f, y - 2 }, { x + 6.5f, y - 2 }, { x + 6.5f, y - 7 } };
			list->AddPolyline(arrow, IM_ARRAYSIZE(arrow), color, ImDrawFlags_None, 1.7f);
			if (item.clicked) tools::refresh_catalog();
		}

		void draw_empty_panel(const launcher::game& game, const ImVec2 pos, const float height)
		{
			const auto state = tools::catalog_status(game.id);
			const bool loading = state == tools::catalog_state::loading || overlay::busy(overlay::task_slot::patches);
			const int rows = loading ? std::clamp(static_cast<int>((height - header_height - 10) / row_height), 1, 3) : 1;
			const float left = pos.x + panel_padding;
			const float right = pos.x + panel_width - panel_padding;
			const float mid = pos.y + header_height * 0.5f;
			const ImVec2 max{ pos.x + panel_width, pos.y + header_height + (loading ? rows * row_height : 78.0f) + 10 };
			draw::rect_filled(pos, max, panel_color, panel_rounding);
			draw::rect(pos, max, title_bar::border_color, 1.0f, panel_rounding);
			draw::text_centered_y(fonts::font_type::bold, 14, left, mid, grey, localization::get(entry::patches_title));
			draw::rect_filled({ left, pos.y + header_height - 1 }, { right, pos.y + header_height }, separator_color);
			if (!loading)
			{
				const auto message = tools::catalog_message(game.id);
				const bool retry = state == tools::catalog_state::unavailable;
				const auto y = pos.y + header_height;
				if (retry)
				{
					const float available = right - left - 100.0f;
					text_fit::draw_line_centered_y(fonts::font_type::bold, 16, left, y + 24, available,
						popup::amber, localization::get(entry::patches_unavailable));
					text_fit::draw_line_centered_y(fonts::font_type::regular, 15, left, y + 51, available, secondary,
						message.empty() ? localization::get(entry::patches_retry_hint) : message);
					if (draw_action_button("##retry_catalog", { right - 90, y + 23 }, localization::get(localization::entry::tools_list_retry),
						update_colors, tools::can_refresh_catalog(), 90))
					{
						tools::refresh_catalog();
					}
				}
				else
				{
					draw_refresh(right, mid, false, game);
					text_fit::draw_wrapped(fonts::font_type::bold, 15, { left, y + 20 }, right - left, secondary, message, 3);
				}
				return;
			}
			const auto label = localization::get(entry::patches_loading);
			const auto x = right - refresh_space - draw::text_size(fonts::font_type::bold, 14, label).x;
			draw_refresh(right, mid, true, game);
			draw::text_centered_y(fonts::font_type::bold, 14, x, mid, secondary, label);
			constexpr float widths[] = { 108, 146, 85 };
			for (int i = 0; i < rows; ++i)
			{
				const auto y = pos.y + header_height + i * row_height;
				const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 3.8f - i * 0.8f);
				const auto tint = IM_COL32(152, 173, 206, static_cast<int>(23 + pulse * 26));
				if (i) draw::rect_filled({ left, y - 1 }, { right, y }, separator_color);
				draw::rect_filled({ left, y + 11 }, { left + widths[i], y + 24 }, tint, 4);
				draw::rect_filled({ left, y + 35 }, { left + widths[i] + 85, y + 44 }, tint, 4);
				draw::rect_filled({ right - 86, y + 13 }, { right, y + 43 }, tint, 5);
			}
		}

		struct category_tab
		{
			const utils::tool_manifest::group* group = nullptr;
			std::vector<listing> rows;
		};

		// Filter only the displayed rows. Installation and updates use the complete catalog.
		std::map<size_t, category_tab> group_rows(listing remaining)
		{
			std::map<size_t, category_tab> tabs;
			std::vector<listing> projects;
			std::unordered_map<std::string, std::vector<listing>> addons;
			// A child can precede its parent. Keep orphaned rows accessible on their own.
			for (const auto& item : remaining)
			{
				if (item.def->addon_for.empty()) addons.try_emplace(item.def->id);
			}
			while (!remaining.empty())
			{
				size_t count = 1;
				while (count < remaining.size() && remaining[count].def->id == remaining.front().def->id
					&& remaining[count].status != tools::state::delisted)
				{
					++count;
				}
				const auto parent = addons.find(remaining.front().def->addon_for);
				auto& rows = parent == addons.end() ? projects : parent->second;
				rows.push_back(remaining.first(count));
				remaining = remaining.subspan(count);
			}
			for (const auto row : projects)
			{
				const auto& project = *row.front().def;
				auto& tab = tabs[project.category.order];
				tab.group = &project.category;
				tab.rows.push_back(row);
				if (const auto it = addons.find(project.id); it != addons.end())
				{
					tab.rows.insert(tab.rows.end(), it->second.begin(), it->second.end());
					addons.erase(it);
				}
			}
			return tabs;
		}

		void draw_categories(const std::map<size_t, category_tab>& tabs, const category_tab& active,
			const ImVec2 pos, const ImU32 accent, std::string& selected)
		{
			constexpr auto font = fonts::font_type::bold;
			constexpr auto size = 14.0f;
			constexpr auto width = panel_width - 2 * panel_padding;
			float text_width = 0;
			for (const auto& [order, tab] : tabs)
			{
				text_width += draw::text_size(font, size, tab.group->name).x;
			}
			const auto spacing = (width - text_width) / static_cast<float>(tabs.size());
			if (spacing < 12.0f)
			{
				// A long list of categories must not push the install controls off screen.
				ImGui::SetCursorScreenPos(pos);
				ImGui::SetNextItemWidth(width);
				ImGui::PushFont(fonts::get(font), size);
				ImGui::PushStyleColor(ImGuiCol_PopupBg, popup::background_color);
				ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 10.0f, 7.0f });
				if (ImGui::BeginCombo("##categories", active.group->name.c_str()))
				{
					for (const auto& [order, tab] : tabs)
					{
						ImGui::PushID(static_cast<int>(order));
						if (ImGui::Selectable(tab.group->name.c_str(), &tab == &active))
						{
							selected = tab.group->id;
						}
						ImGui::PopID();
					}
					ImGui::EndCombo();
				}
				ImGui::PopStyleVar();
				ImGui::PopStyleColor();
				ImGui::PopFont();
				return;
			}

			auto x = pos.x;
			for (const auto& [order, tab] : tabs)
			{
				const auto& label = tab.group->name;
				const auto w = draw::text_size(font, size, label).x + spacing;
				ImGui::PushID(static_cast<int>(order));
				const auto item = draw::button("##category", { w, tabs_height }).place({ x, pos.y });
				ImGui::PopID();
				if (item.clicked)
				{
					selected = tab.group->id;
				}
				const auto current = &tab == &active;
				if (current || item.hovered)
				{
					const auto tint = current ? (accent & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 26) : IM_COL32(255, 255, 255, 14);
					draw::rect_filled(item.min, item.max, tint, 4.0f);
				}
				if (current)
				{
					draw::rect_filled({ item.min.x, item.max.y - 2.0f }, item.max, accent);
				}
				draw::text_centered_y(font, size, x + spacing * 0.5f, pos.y + tabs_height * 0.5f,
					current || item.hovered ? IM_COL32_WHITE : secondary, label);
				x += w;
			}
		}

		constexpr auto description_size = 14.0f;
		constexpr auto line_step = 17.0f;
		constexpr auto menu_width = 30.0f;
		constexpr auto action_gap = 5.0f;
		constexpr auto variant_width = 72.0f;
		constexpr auto row_font = fonts::font_type::bold;
		constexpr auto addon_indent = 30.0f;

		struct installed_release
		{
			const tools::tool& project;
			std::string variant, version;
			bool outdated, retired;
		};

		std::vector<installed_release> installed_releases(const listing items, const bool updates_only = false)
		{
			std::vector<installed_release> result;
			for (const auto& item : items)
			{
				if (updates_only && !item.affects_launch()) continue;
				const bool update = item.status == tools::state::update_available;
				if (item.installed && (!updates_only || update))
				{
					result.push_back({ *item.def, item.def->variant_name, item.installed_version, update, false });
				}
				for (const auto& retired : item.retired)
				{
					result.push_back({ *item.def, retired.name, retired.version, true, true });
				}
			}
			return result;
		}

		void wrap(std::vector<std::string_view>& lines, const std::string& text, const float size, const float width)
		{
			lines.clear();
			const auto font = fonts::get(row_font);
			const auto end = text.data() + text.size();
			for (const char* start = text.data(); start < end;)
			{
				const auto stop = font->CalcWordWrapPosition(size, start, end, width);
				lines.emplace_back(start, stop);
				start = stop;
				while (start < end && (*start == ' ' || *start == '\t')) ++start;
				if (start < end && *start == '\n') ++start;
			}
		}

		struct variant_action
		{
			entry label, tooltip;
			ImU32 color;
			bool enabled = true;
		};

		struct row_layout
		{
			listing choices;
			std::string description, version, badge, tooltip, action, status;
			std::vector<std::string_view> title_lines, lines;
			const tools::tool_info* menu = nullptr;
			button_colors colors = download_colors;
			size_t installed = 0;
			bool reverting = false;
			bool has_local_copy = false;
			bool warning = false;
			bool addon = false;
			float action_width = 0;
			float action_top = 13;
			float title_size = 17;
			float description_top = 31;
			float height = row_height;

			row_layout(const listing row, const std::string_view parent) : choices(row)
			{
				const auto& info = row.front();
				const auto& project = *info.def;
				addon = !project.addon_for.empty() && project.addon_for == parent;
				installed = std::ranges::count(row, true, &tools::tool_info::installed);
				description = project.mandatory && project.description.empty() ? localization::c_str(entry::patches_required) : project.description;
				const auto versions = installed_releases(row);
				has_local_copy = !versions.empty();
				version = version_label(has_local_copy ? versions.front().version : project.version);
				if (!has_local_copy) tooltip = localization::format(entry::patches_available_version, version);
				for (const auto& release : versions)
				{
					warning |= release.outdated || release.version.empty();
					if (!tooltip.empty()) tooltip += "\n";
					tooltip += release.version.empty() ? localization::c_str(entry::patches_unknown_version)
						: localization::format(entry::patches_installed_version, version_label(release.version));
					if (!release.variant.empty()) tooltip += " (" + release.variant + ")";
					if (release.retired) tooltip += std::format(" - {}", localization::get(entry::patches_retired));
					else if (release.outdated) tooltip += " - " + localization::format(entry::patches_latest_version, version_label(project.version));
				}
				if (versions.size() > 1)
				{
					version = localization::c_str(entry::patches_multiple);
					warning = true;
				}
				if (std::ranges::any_of(row, [](const auto& choice) { return choice.installed && choice.filtered_assets; }))
				{
					if (!description.empty()) description += " ";
					description += localization::c_str(entry::patches_skipped_files);
					warning = true;
				}
				if (std::ranges::any_of(row, [](const auto& choice) { return choice.status == tools::state::loading; }))
				{
					status = localization::get(entry::tools_list_checking);
					action_width = std::min(button_width, draw::text_size(row_font, 15, status).x);
					return;
				}
				if (row.size() > 1)
				{
					const bool choose_repair = std::ranges::any_of(row, [](const auto& choice)
						{ return choice.choose_repair && choice.can_repair(); });
					const bool needs_choice = std::ranges::any_of(row, &tools::tool_info::needs_choice);
					if (installed > 1)
					{
						description = localization::c_str(entry::patches_choose_keep);
					}
					else if (needs_choice)
					{
						description = localization::c_str(entry::patches_choose_update);
					}
					else if (!choose_repair)
					{
						for (const auto& choice : row)
						{
							if (choice.status == tools::state::unavailable) continue;
							if (choice.installed) menu = &choice;
							if ((!choice.wanted && !choice.can_repair()) || (choice.installed && choice.status == tools::state::ready)) continue;
							reverting = installed == 1 && !choice.installed;
							menu = reverting ? nullptr : &choice;
							if (choice.status == tools::state::update_available)
							{
								description = localization::format(entry::patches_variant_update_to,
									choice.def->variant_name, version_label(choice.def->version));
							}
							else
							{
								description = localization::format(choice.can_repair() ? entry::patches_variant_repair
									: entry::patches_variant_retry, choice.def->variant_name);
							}
							break;
						}
					}
					if (row.size() == 2)
					{
						action_width = variant_width * 2 + action_gap;
						return;
					}

					action_width = button_width;
					if (installed > 1 || needs_choice)
					{
						action = localization::get(entry::patches_select);
						colors = update_colors;
					}
					else if (choose_repair || (menu && menu->can_repair()))
					{
						action = localization::get(entry::tools_list_repair);
						colors = repair_colors;
					}
					else if (menu && menu->installed && menu->status == tools::state::update_available)
					{
						action = localization::get(entry::tools_list_update);
						colors = update_colors;
					}
					else if (installed)
					{
						action = std::ranges::find(row, true, &tools::tool_info::installed)->def->variant_name;
						colors = { IM_COL32(35, 47, 67, 255), IM_COL32(52, 64, 87, 255) };
					}
					else
					{
						action = localization::get(menu ? entry::tools_list_retry : entry::tools_list_install);
					}
					return;
				}

				if (info.status == tools::state::delisted)
				{
					description = localization::c_str(entry::patches_delisted);
					menu = &info;
				}
				else if (info.status == tools::state::unavailable)
				{
					description = project.unavailable ? project.unavailable->text()
						: localization::c_str(entry::patches_missing_dependency);
					if (info.installed && !project.addon_for.empty()) menu = &info;
					else status = localization::get(localization::entry::tools_list_unavailable);
				}
				else if (info.needs_choice && (info.installed || !info.wanted))
				{
					const bool keep = info.installed && info.status == tools::state::ready;
					description = localization::format(keep ? entry::patches_keep_current : entry::patches_select_current,
						project.variant_name);
					action = localization::get(!info.installed ? entry::patches_select
						: keep ? entry::patches_keep : entry::tools_list_update);
					colors = update_colors;
				}
				else
				{
					if (info.installed || info.wanted) menu = &info;
					if (info.can_repair())
					{
						action = localization::get(localization::entry::tools_list_repair);
						colors = repair_colors;
					}
					else if (info.installed && info.status == tools::state::update_available)
					{
						action = std::format("{} {}", localization::get(localization::entry::tools_list_update), version_label(project.version));
						colors = update_colors;
					}
					else if (!info.installed)
					{
						action = localization::get(info.wanted ? localization::entry::tools_list_retry : localization::entry::tools_list_install);
					}
				}
				if (!status.empty()) action_width = std::min(button_width, draw::text_size(row_font, 15, status).x);
				if (!action.empty()) action_width = std::clamp(draw::text_size(row_font, 14, action).x + 18, 78.0f, 115.0f);
			}

			variant_action option(const tools::tool_info& info) const
			{
				constexpr auto blue = IM_COL32(142, 189, 255, 255);
				if (info.status == tools::state::unavailable)
					return { entry::tools_list_unavailable, entry::patches_variant_unavailable, grey, false };
				if (info.installed && (installed > 1 || reverting || info.needs_choice))
					return { entry::patches_keep, entry::patches_variant_keep, blue };
				if (info.installed && info.status == tools::state::update_available)
					return { entry::tools_list_update, entry::patches_variant_update, blue };
				if (info.can_repair())
					return { entry::tools_list_repair, entry::patches_variant_repair, popup::amber };
				if (info.installed)
					return { entry::patches_confirm_installed, entry::patches_variant_installed, installed_color, false };
				if (info.wanted)
					return { entry::tools_list_retry, entry::patches_variant_retry, blue };
				if (installed)
					return { entry::profiles_ui_switch, entry::patches_variant_switch, blue };
				return { entry::tools_list_install, entry::patches_variant_install, installed_color };
			}

			float menu_space() const
			{
				return menu ? menu_width + (action_width ? action_gap : 0) : 0;
			}

			void measure(float width)
			{
				const auto& project = *choices.front().def;
				if (addon) width -= addon_indent;
				const auto text_width = width - action_width - menu_space() - 9;
				const auto icon = project.docs_url.empty() ? 0.0f : 27.0f;
				// Reserve the inline badge and documentation link before wrapping long names.
				badge = popup::fit_text(row_font, 13, version, std::clamp(text_width - icon - 84, 24.0f, 76.0f));
				const auto badge_width = draw::text_size(row_font, 13, badge).x + (has_local_copy && !warning ? 32 : 19);
				const auto name_width = text_width - badge_width - icon;
				title_size = addon || draw::text_size(row_font, 17, project.name).x > name_width ? 15.0f : 17.0f;
				wrap(title_lines, project.name, title_size, std::max(40.0f, name_width));
				if (title_lines.empty()) title_lines.push_back(localization::c_str(entry::patches_untitled));
				const auto extra_title = 18.0f * (static_cast<float>(title_lines.size()) - 1);
				// Move controls up when the description needs the full width below them.
				const bool below = draw::text_size(row_font, description_size, description).x > text_width;
				action_top = below ? 5.0f : 13.0f;
				description_top = std::max(31.0f + extra_title, below ? 36.0f : 0.0f);
				wrap(lines, description, description_size, below ? width : text_width);
				height = std::max(row_height, description_top + line_step * static_cast<float>(lines.size()) + 8.0f);
				if (addon && lines.empty() && title_lines.size() == 1)
				{
					height = 46;
					action_top = 6;
				}
			}
		};

		void draw_docs(const tools::tool& project, const float x, const float y)
		{
			const auto item = draw::button("##docs", { 24, 26 }).place({ x - 12, y - 13 });
			const auto color = item.hovered ? IM_COL32_WHITE : secondary;
			if (item.hovered)
			{
				draw::rect_filled(item.min, item.max, IM_COL32(148, 170, 206, 45), 4.0f);
				ImGui::SetTooltip("%s", localization::format(entry::patches_docs, project.name, project.docs_url).c_str());
			}
			for (const float side : { -1.0f, 1.0f })
			{
				const ImVec2 page[] = {
					{ x, y - 4 }, { x + 3 * side, y - 5.5f }, { x + 7 * side, y - 5.5f },
					{ x + 7 * side, y + 4.5f }, { x + 3 * side, y + 4.5f }, { x, y + 6 }
				};
				ImGui::GetWindowDrawList()->AddPolyline(page, IM_ARRAYSIZE(page), color, ImDrawFlags_None, 1.4f);
			}
			draw::line({ x, y - 4 }, { x, y + 6 }, color, 1.4f);
			if (item.clicked)
			{
				const auto url = utils::string::from_utf8(project.docs_url);
				ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			}
		}

		void draw_details(const row_layout& layout, const ImVec2 pos)
		{
			const auto& info = layout.choices.front();
			const auto& project = *info.def;
			const auto title_y = pos.y + (layout.lines.empty() && layout.title_lines.size() == 1
				? layout.action_top + button_height / 2 : 18);
			float y = title_y;
			float end = pos.x;
			for (const auto line : layout.title_lines)
			{
				draw::text_centered_y(row_font, layout.title_size, pos.x, y, IM_COL32_WHITE, line);
				end = pos.x + draw::text_size(row_font, layout.title_size, line).x;
				y += 18;
			}
			y -= 18;
			const bool checked = layout.has_local_copy && !layout.warning;
			const auto color = layout.warning ? popup::amber : checked ? installed_color : secondary;
			const auto background = layout.warning ? IM_COL32(251, 191, 36, 34) :
				checked ? IM_COL32(40, 202, 132, 38) : IM_COL32(148, 170, 206, 33);
			const ImVec2 min{ end + 7, y - 10 };
			const float label_x = min.x + (checked ? 19 : 6);
			const ImVec2 max{ label_x + draw::text_size(row_font, 13, layout.badge).x + 6, y + 10 };
			draw::rect_filled(min, max, background, 4);
			if (checked)
			{
				draw::line({ min.x + 5, y }, { min.x + 8, y + 3 }, color, 1.6f);
				draw::line({ min.x + 8, y + 3 }, { min.x + 14, y - 3 }, color, 1.6f);
			}
			draw::text_centered_y(row_font, 13, label_x, y, color, layout.badge);
			if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(min, max))
			{
				timestamp_tooltip(layout.tooltip, entry::patches_released, project.released_at);
			}
			if (!project.docs_url.empty()) draw_docs(project, max.x + 15, y);

			const bool mandatory = project.mandatory || info.status == tools::state::delisted || layout.installed > 1;
			y = pos.y + layout.description_top;
			for (const auto line : layout.lines)
			{
				draw::text(row_font, description_size, { pos.x, y }, mandatory ? IM_COL32(255, 190, 90, 255) : secondary, line);
				y += line_step;
			}
		}

		void draw_menu(const tools::tool_info& info, const ImVec2 pos, const bool busy)
		{
			ImGui::BeginDisabled(busy);
			const auto item = draw::button("##more", { menu_width, button_height }).place(pos);
			ImGui::EndDisabled();
			const auto hovered = item.hovered && !busy;
			draw::rect_filled(item.min, item.max, hovered ? IM_COL32(52, 64, 87, 255) : IM_COL32(35, 47, 67, 255), 5);
			for (int i = -1; i <= 1; ++i)
			{
				ImGui::GetWindowDrawList()->AddCircleFilled({ pos.x + 15 + i * 6, pos.y + 15 }, 1.6f,
					busy ? grey : hovered ? IM_COL32_WHITE : secondary);
			}
			if (hovered) ImGui::SetTooltip("%s", localization::c_str(entry::patches_more));
			if (item.clicked && !busy) ImGui::OpenPopup("##actions");

			constexpr auto width = 126.0f;
			constexpr auto height = button_height + 12;
			const float top = item.max.y + height + 5 < ImGui::GetIO().DisplaySize.y ? item.max.y + 4 : pos.y - height - 4;
			ImGui::SetNextWindowPos({ item.max.x - width, top });
			ImGui::SetNextWindowSize({ width, height });
			ImGui::PushStyleColor(ImGuiCol_PopupBg, popup::background_color);
			ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);
			ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 6);
			if (ImGui::BeginPopup("##actions", ImGuiWindowFlags_NoScrollbar))
			{
				const auto origin = ImGui::GetWindowPos();
				const auto label = info.installed || info.status == tools::state::delisted
					? localization::get(localization::entry::tools_list_uninstall) : localization::get(localization::entry::profiles_ui_cancel);
				if (busy || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				{
					ImGui::CloseCurrentPopup();
				}
				else if (draw_action_button("##remove", { origin.x + 6, origin.y + 6 }, label, uninstall_colors, true, width - 12))
				{
					ImGui::CloseCurrentPopup();
					tools::set_wanted(*info.def, false);
				}
				ImGui::EndPopup();
			}
			ImGui::PopStyleVar();
			ImGui::PopStyleColor(2);
		}

		constexpr auto variant_step = 34.0f;

		void draw_variant_option(const row_layout& layout, const tools::tool_info& choice)
		{
			const auto& variant = *choice.def;
			const auto action = layout.option(choice);
			ImGui::PushID(variant.variant_id.c_str());
			const auto flags = action.enabled ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled;
			if (ImGui::Selectable("##choose", false, flags, { 0, variant_step }))
				tools::set_wanted(variant, true);
			if (&choice == layout.menu) ImGui::SetItemDefaultFocus();
			ImGui::PopID();
			if (!ImGui::IsItemVisible()) return;

			const auto left = ImGui::GetItemRectMin();
			const auto right = ImGui::GetItemRectMax().x - 8;
			const auto y = left.y + variant_step / 2;
			const auto verb = text_fit::draw_line_right_centered_y(row_font, 12, right, y,
				100, action.color, localization::get(action.label));
			const auto name = text_fit::draw_line_centered_y(row_font, 14, left.x + 8, y,
				right - left.x - verb.size.x - 22, action.enabled ? IM_COL32_WHITE : action.color, variant.variant_name);
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			{
				if (action.enabled) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				if (name.truncated || verb.truncated)
					ImGui::SetTooltip("%s", localization::format(action.tooltip, variant.variant_name).c_str());
			}
		}

		void draw_variant_menu(const row_layout& layout, const ImVec2 pos, const bool busy)
		{
			ImGui::BeginDisabled(busy);
			const auto button = draw::button("##variants", { layout.action_width, button_height }).place(pos);
			ImGui::EndDisabled();
			const bool open = ImGui::IsPopupOpen("##options");
			const auto color = busy ? grey : IM_COL32_WHITE;
			draw::rect_filled(button.min, button.max, (button.hovered || open) ? layout.colors.hovered : layout.colors.normal, 5);
			const auto mid = pos.y + button_height / 2;
			const auto label = text_fit::draw_line_centered(row_font, 14, pos.x + 6, mid,
				layout.action_width - 30, color, layout.action);
			text_fit::tooltip_if_truncated(label.truncated, button.min, button.max, layout.action);
			const auto x = button.max.x - 14;
			const auto dy = open ? -2.0f : 2.0f;
			draw::line({ x - 4, mid - dy }, { x, mid + dy }, color, 1.6f);
			draw::line({ x, mid + dy }, { x + 4, mid - dy }, color, 1.6f);

			if (button.clicked && !busy) ImGui::OpenPopup("##options");
			if (!ImGui::IsPopupOpen("##options")) return;

			constexpr auto width = 256.0f;
			constexpr auto padding = 6.0f;
			constexpr size_t max_visible = 5;
			const auto height = variant_step * static_cast<float>(std::min(layout.choices.size(), max_visible)) + 2 * padding;
			const auto below = button.max.y + 4;
			const auto top = below + height <= ImGui::GetIO().DisplaySize.y ? below : pos.y - height - 4;
			ImGui::SetNextWindowPos({ button.max.x - width, top });
			ImGui::SetNextWindowSize({ width, height });
			ImGui::PushStyleColor(ImGuiCol_PopupBg, popup::background_color);
			ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);
			ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(255, 255, 255, 30));
			ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(255, 255, 255, 45));
			ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 6);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { padding, padding });
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0, 0 });
			popup::push_scrollbar_style();
			if (ImGui::BeginPopup("##options", ImGuiWindowFlags_NoMove))
			{
				if (busy || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
					ImGui::CloseCurrentPopup();
				else
				{
					for (const auto& choice : layout.choices)
					{
						draw_variant_option(layout, choice);
					}
				}
				ImGui::EndPopup();
			}
			popup::pop_scrollbar_style();
			ImGui::PopStyleVar(3);
			ImGui::PopStyleColor(4);
		}

		void draw_variants(const row_layout& layout, const ImVec2 pos, const bool busy)
		{
			for (size_t i = 0; i < layout.choices.size(); ++i)
			{
				const auto& info = layout.choices[i];
				const auto& variant = *info.def;
				const auto action = layout.option(info);
				const auto colors = info.can_repair() ? repair_colors : layout.installed ? update_colors : download_colors;
				const auto label = action.label == entry::patches_keep
					? localization::format(action.tooltip, variant.variant_name) : variant.variant_name;
				const ImVec2 button{ pos.x + static_cast<float>(i) * (variant_width + action_gap), pos.y };
				if (action.label == entry::patches_confirm_installed)
				{
					const ImVec2 end{ button.x + variant_width, button.y + button_height };
					draw::rect_filled(button, end, IM_COL32(40, 202, 132, 38), 5);
					text_fit::draw_line_centered(row_font, 14, button.x + 4, button.y + button_height / 2,
						variant_width - 8, installed_color, label);
					if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(button, end))
					{
						ImGui::SetTooltip("%s", localization::format(entry::patches_variant_installed, variant.variant_name).c_str());
					}
					continue;
				}
				ImGui::PushID(variant.variant_id.c_str());
				if (draw_action_button("##variant", button, label, colors, !busy && action.enabled, variant_width))
				{
					tools::set_wanted(variant, true);
				}
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				{
					ImGui::SetTooltip("%s", localization::format(action.tooltip, variant.variant_name).c_str());
				}
				ImGui::PopID();
			}
		}

		void draw_row(const row_layout& layout, const ImVec2 pos, const float width, const bool busy)
		{
			const auto& info = layout.choices.front();
			const auto right = pos.x + width;
			if (layout.addon)
			{
				draw::rect_filled({ pos.x - 6, pos.y }, { right + 6, pos.y + layout.height - 5 },
					IM_COL32(127, 167, 234, 21), 6);
				const auto x = pos.x + 12;
				const auto y = pos.y + (layout.lines.empty() ? 21 : 18);
				constexpr auto tint = IM_COL32(146, 192, 255, 255);
				// Plug outline, aligned with the add-on title.
				auto* list = ImGui::GetWindowDrawList();
				list->AddRect({ x - 5, y - 3 }, { x + 5, y + 4 }, tint, 3, ImDrawFlags_RoundCornersBottom, 1.6f);
				for (const auto dx : { -2.5f, 2.5f })
					draw::line({ x + dx, y - 7 }, { x + dx, y - 3 }, tint, 1.6f);
				draw::line({ x, y + 4 }, { x, y + 8 }, tint, 1.6f);
				if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect({ x - 11, y - 11 }, { x + 11, y + 11 }))
				{
					ImGui::BeginTooltip();
					ImGui::PushTextWrapPos(340);
					ImGui::TextUnformatted(localization::c_str(entry::patches_addon));
					ImGui::PopTextWrapPos();
					ImGui::EndTooltip();
				}
			}
			draw_details(layout, { pos.x + (layout.addon ? addon_indent : 0), pos.y });
			const auto top = pos.y + layout.action_top;
			const ImVec2 button{ right - layout.menu_space() - layout.action_width, top };
			if (layout.menu) draw_menu(*layout.menu, { right - menu_width, top }, busy);
			if (!layout.status.empty())
			{
				draw_status_text(layout.status, right, top + button_height / 2, grey);
			}
			else if (layout.choices.size() > 2)
			{
				draw_variant_menu(layout, button, busy);
			}
			else if (layout.choices.size() == 2)
			{
				draw_variants(layout, button, busy);
			}
			else if (!layout.action.empty())
			{
				if (draw_action_button("##action", button, layout.action, layout.colors, !busy, layout.action_width))
				{
					tools::set_wanted(*info.def, true);
				}
				if (info.status == tools::state::update_available && info.def->released_at && ImGui::IsWindowHovered()
					&& ImGui::IsMouseHoveringRect(button, { button.x + layout.action_width, button.y + button_height }))
				{
					timestamp_tooltip(layout.action, entry::patches_released, info.def->released_at);
				}
			}
		}
#else
		struct row_layout
		{
			text_fit::fitted_line name;
			text_fit::wrapped_text description;
			float height = row_height;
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
			layout.height = std::max(row_height,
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
#endif
	}

#ifdef CPL_MANIFEST_TOOLS
	bool confirm_play(const bool requested, const bool enabled)
	{
		constexpr auto id = "##outdated_patches";
		if (!requested && !ImGui::IsPopupOpen(id)) return false;

		// Read all categories, including updates discovered while the dialog is open.
		const auto tools = tools::get_tools(launcher::get()->current_game_->id);
		const auto updates = installed_releases(tools, true);
		if (requested)
		{
			if (updates.empty()) return enabled;
			ImGui::OpenPopup(id);
		}

		const auto screen = ImGui::GetIO().DisplaySize;
		constexpr auto line = 33.0f;
		const auto list_height = line * static_cast<float>(std::clamp<size_t>(updates.size(), 1, 5));
		const auto height = popup::header_height + 36 + list_height + 84;
		ImGui::SetNextWindowSize({ popup::width, height });
		ImGui::SetNextWindowPos({ screen.x * 0.5f, screen.y * 0.5f }, ImGuiCond_Always, { 0.5f, 0.5f });
		ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, popup::overlay_color);
		const bool open = ImGui::BeginPopupModal(id, nullptr,
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
		ImGui::PopStyleColor();
		if (!open) return false;

		const auto origin = ImGui::GetWindowPos();
		const auto left = origin.x + popup::padding;
		const auto right = left + popup::content_width;
		const auto top = origin.y + popup::header_height;
		popup::frame(origin, { origin.x + popup::width, origin.y + height });
		const auto close = popup::header(origin, localization::get(entry::patches_confirm_title),
			localization::get(entry::patches_confirm_warning), popup::amber);

		constexpr auto bold = fonts::font_type::bold;
		text_fit::draw_line(bold, 13, { left, top + 14 }, 290, secondary, localization::c_str(entry::patches_confirm_patch));
		text_fit::draw_line(bold, 13, { right - 218, top + 14 }, 104, secondary, localization::c_str(entry::patches_confirm_installed));
		text_fit::draw_line(bold, 13, { right - 104, top + 14 }, 92, secondary, localization::c_str(entry::patches_confirm_latest));
		ImGui::SetCursorScreenPos({ left, top + 36 });
		popup::push_scrollbar_style();
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0, 0 });
		if (ImGui::BeginChild("##versions", { popup::content_width, list_height }))
		{
			for (const auto& item : updates)
			{
				const auto& p = item.project;
				const auto title = item.variant.empty() ? p.name : p.name + " (" + item.variant + ")";
				const auto y = ImGui::GetCursorScreenPos().y + line * 0.5f;
				draw::text_centered_y(bold, 16, left, y, IM_COL32_WHITE, popup::fit_text(bold, 16, title, 290));
				popup::message(right - 218, y, 104, popup::amber, version_label(item.version));
				popup::message(right - 104, y, 92, installed_color, item.retired ? localization::c_str(entry::patches_confirm_choose) : version_label(p.version));
				ImGui::Dummy({ 0, line });
			}
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
		popup::pop_scrollbar_style();

		const float y = top + 36 + list_height + 20;
		draw::line({ left, y - 10 }, { right, y - 10 }, separator_color);
		const bool review = popup::button("##review", { right - 196, y }, 196,
			localization::get(entry::patches_confirm_review), popup::primary);
		const bool play = popup::button("##proceed", { right - 400, y }, 192,
			localization::get(entry::patches_confirm_play), popup::neutral, enabled);
		const bool cancel = close || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || updates.empty();
		if (review && !cancel) review_project = updates.front().project.id;
		if (review || play || cancel) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return play && !cancel;
	}
#endif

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
#ifdef CPL_MANIFEST_TOOLS
			draw_empty_panel(*game, pos, height);
#endif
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

		auto busy = overlay::busy() || overlay::busy(overlay::task_slot::background);
		auto rows_top = header_height;
		auto content_width = panel_width - panel_padding * 2.0f;
#ifdef CPL_MANIFEST_TOOLS
		const bool playing = tools::game_running();
		busy |= playing;
		const auto tabs = group_rows(tools);
		static std::map<std::string, std::string> selections;
		auto& selected = selections.try_emplace(game->id, tabs.begin()->second.group->id).first->second;
		if (!review_project.empty())
		{
			for (const auto& [_, tab] : tabs)
			{
				if (std::ranges::any_of(tab.rows, [](listing row) { return row.front().def->id == review_project; }))
				{
					selected = tab.group->id;
					break;
				}
			}
		}
		auto active = std::ranges::find_if(tabs, [&](const auto& pair) { return pair.second.group->id == selected; });
		if (active == tabs.end())
		{
			active = tabs.begin();
			selected = active->second.group->id;
			scroll = 0.0f;
		}
		// Keep the installation group visible even if only delisted projects remain.
		const bool show_categories = tabs.size() > 1 || (!active->second.group->id.empty()
			&& std::ranges::all_of(tools, [](const auto& item) { return item.status == tools::state::delisted; }));
		if (show_categories)
		{
			rows_top += tabs_height;
		}
		const auto& rows = active->second.rows;
		std::vector<row_layout> layouts;
		layouts.reserve(rows.size());
		std::string_view parent;
		for (const auto row : rows)
		{
			layouts.emplace_back(row, parent);
			if (!layouts.back().addon) parent = row.front().def->id;
		}
		const auto measure = [&]
		{
			float total = 0;
			for (auto& layout : layouts)
			{
				layout.measure(content_width);
				total += layout.height;
			}
			return total;
		};
#else
		const auto& rows = tools;
		std::vector<row_layout> layouts;
		layouts.reserve(rows.size());
		const auto measure = [&]
		{
			layouts.clear();
			float total = 0;
			for (const auto& info : rows)
			{
				layouts.push_back(measure_row(info, content_width, busy));
				total += layouts.back().height;
			}
			return total;
		};
#endif
		auto rows_height = measure();
		const auto max_view_height = std::max(row_height, height - rows_top - panel_padding * 0.5f);
		const auto scrollable = rows_height > max_view_height;
		if (scrollable)
		{
			content_width -= scrollbar_width + scrollbar_gap;
			rows_height = measure();
		}
		const auto view_height = std::min(rows_height, max_view_height);
		const auto max_scroll = std::max(0.0f, rows_height - view_height);
#ifdef CPL_MANIFEST_TOOLS
		if (!review_project.empty())
		{
			scroll = 0;
			for (size_t i = 0; i < rows.size() && rows[i].front().def->id != review_project; ++i)
			{
				scroll += layouts[i].height;
			}
			review_project.clear();
		}
#endif

		const auto min = pos;
		const ImVec2 max{ min.x + panel_width, min.y + rows_top + view_height + panel_padding * 0.5f };

		const ImVec2 rows_min{ min.x, min.y + rows_top };
		const ImVec2 rows_max{ max.x, rows_min.y + view_height };

		// mouse wheel
		if (scrollable && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(min, max))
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

#ifdef CPL_MANIFEST_TOOLS
		const auto heading = localization::get(entry::patches_title);
		draw::text_centered_y(fonts::font_type::bold, 14.0f,
			min.x + panel_padding, min.y + header_height * 0.5f, grey, heading);
		const auto count = std::ranges::count_if(rows, [](const listing row)
		{
			return std::ranges::any_of(row, &tools::tool_info::installed);
		});
		const bool checking = overlay::busy(overlay::task_slot::patches);
		const auto label = checking ? localization::c_str(entry::patches_checking)
			: localization::format(count == 1 ? entry::patches_installed_one : entry::patches_installed_many, count);
		const auto x = max.x - panel_padding - refresh_space - draw::text_size(fonts::font_type::bold, 14.0f, label).x;
		const auto y = min.y + header_height * 0.5f;
		const auto notice = playing ? localization::c_str(entry::patches_game_running) : tools::catalog_message(game->id);
		if (!notice.empty())
		{
			const auto start = min.x + panel_padding + draw::text_size(fonts::font_type::bold, 14.0f, heading).x + 14;
			const auto fitted = text_fit::draw_line_centered_y(fonts::font_type::bold, 13.0f, start, y,
				x - start - 22, popup::amber, notice);
			text_fit::tooltip_if_truncated(fitted.truncated, { start, y - 10 }, { x - 22, y + 10 }, notice);
		}
		draw_refresh(max.x - panel_padding, y, checking, *game);
		if (!checking) ImGui::GetWindowDrawList()->AddCircleFilled({ x - 10, y }, 3.5f, count ? installed_color : grey);
		draw::text_centered_y(fonts::font_type::bold, 14.0f, x, y, secondary, label);
		if (show_categories)
		{
			ImGui::PushID(game->id.c_str());
			draw_categories(tabs, active->second, { min.x + panel_padding, min.y + header_height }, game->color, selected);
			ImGui::PopID();
			if (selected != active->second.group->id)
			{
				scroll = 0.0f;
			}
		}
#else
		text_fit::draw_line_centered_y(fonts::font_type::bold, 14.0f,
			min.x + panel_padding, min.y + header_height * 0.5f,
			panel_width - panel_padding * 2.0f, grey,
			localization::get(localization::entry::tools_list_title));
#endif

		draw::rect_filled({ min.x + panel_padding, rows_min.y - 1.0f },
			{ max.x - panel_padding, rows_min.y }, separator_color);

		// rows are clipped to the visible area (also clips button hit-testing)
		ImGui::PushClipRect(rows_min, rows_max, true);
		ImGui::GetForegroundDrawList()->PushClipRect(rows_min, rows_max, true);
		ImGui::GetBackgroundDrawList()->PushClipRect(rows_min, rows_max, true);

		ImGui::PushID("tools");

		auto row_y = rows_min.y - scroll;
		for (size_t i = 0; i < rows.size(); ++i)
		{
			const ImVec2 row_pos{ min.x + panel_padding, row_y };
			const auto& layout = layouts[i];
			row_y += layout.height;

			// skip rows fully outside the view
			if (row_y < rows_min.y || row_pos.y > rows_max.y)
			{
				continue;
			}

#ifdef CPL_MANIFEST_TOOLS
			ImGui::PushID(rows[i].front().def->selection_key().c_str());
			draw_row(layout, row_pos, content_width, busy);
#else
			ImGui::PushID(static_cast<int>(i));
			draw_row(tools[i], layout, row_pos, content_width, busy);
#endif
			ImGui::PopID();

#ifdef CPL_MANIFEST_TOOLS
			if (i + 1 < layouts.size() && layouts[i + 1].addon) continue;
#endif
			// no separator after the last row
			if (i + 1 < rows.size())
			{
				draw::rect_filled({ row_pos.x, row_y - 1.0f },
					{ row_pos.x + content_width, row_y }, separator_color);
			}
		}

		ImGui::PopID();

		ImGui::GetBackgroundDrawList()->PopClipRect();
		ImGui::GetForegroundDrawList()->PopClipRect();
		ImGui::PopClipRect();
	}
}
