#include <std_include.hpp>

#include "profiles.hpp"
#include "settings.hpp"
#include "title_bar.hpp"

#include <components/profiles.hpp>
#include <components/steam_shortcuts.hpp>
#include <components/window.hpp>
#include <utils/imgui/draw.hpp>

namespace profiles_ui
{
	namespace
	{
		// same measurements as the settings popup
		constexpr auto popup_width = 580.0f;
		constexpr auto popup_padding = 28.0f;
		constexpr auto header_height = 72.0f;
		constexpr auto row_height = 56.0f;
		constexpr auto row_gap = 4.0f;
		constexpr auto row_inset = 14.0f;
		constexpr auto row_rounding = 6.0f;
		constexpr auto row_width = popup_width - popup_padding * 2.0f;
		constexpr auto rows_padding = 12.0f;

		constexpr auto control_height = 36.0f;
		constexpr auto control_rounding = 6.0f;
		constexpr auto button_gap = 8.0f;
		constexpr auto small_button_width = 86.0f;
		constexpr auto switch_width = 96.0f;
		constexpr auto icon_button_size = control_height;

		constexpr auto scrollbar_size = 8.0f;
		constexpr auto scrollbar_gap = 6.0f;

		constexpr auto footer_row_height = control_height + popup_padding;
		constexpr auto message_height = 22.0f;

		constexpr auto grey = IM_COL32(150, 150, 150, 255);
		constexpr auto amber = IM_COL32(251, 191, 36, 255);
		constexpr auto accent = IM_COL32(59, 130, 246, 255);
		constexpr auto separator_color = IM_COL32(255, 255, 255, 25);

		struct button_style
		{
			ImU32 normal, hovered;
		};

		constexpr button_style neutral{ IM_COL32(255, 255, 255, 35), IM_COL32(255, 255, 255, 60) };
		constexpr button_style primary{ IM_COL32(59, 130, 246, 200), IM_COL32(88, 152, 255, 255) };
		constexpr button_style danger{ IM_COL32(200, 60, 60, 200), IM_COL32(230, 80, 80, 255) };

		enum class edit_mode { none, create, rename, remove };

		bool visible = false;
		bool focus_window = false;
		bool focus_name = false;
		bool reset_scroll = false;
		profiles::index catalog;
		unsigned int editing_id = 0;
		edit_mode editing = edit_mode::none;
		std::array<char, 193> name{};
		std::string error;

		void refresh()
		{
			catalog = profiles::list();
		}

		void start_edit(const edit_mode mode, const unsigned int id = 0, const std::string& value = {})
		{
			editing = mode;
			editing_id = id;
			error.clear();
			std::snprintf(name.data(), name.size(), "%s", value.c_str());
			focus_name = mode == edit_mode::create || mode == edit_mode::rename;
		}

		void stop_edit()
		{
			editing = edit_mode::none;
			editing_id = 0;
		}

		void close()
		{
			stop_edit();
			visible = false;
		}

		// runs a profile operation, keeping the popup usable when it fails
		template <typename Func>
		void attempt(Func&& action)
		{
			try
			{
				action();
				error.clear();
			}
			catch (const std::exception& e)
			{
				error = e.what();
			}

			try
			{
				refresh();
			}
			catch (const std::exception& e)
			{
				catalog = {};
				error = e.what();
			}
		}

		// trims from the end, keeping whole UTF-8 characters
		std::string fit_text(const fonts::font_type font, const float size, const std::string& text, const float max_width)
		{
			if (draw::text_size(font, size, text).x <= max_width)
			{
				return text;
			}

			auto result = text;
			while (!result.empty() && draw::text_size(font, size, result + "...").x > max_width)
			{
				result.pop_back();
				while (!result.empty() && (static_cast<unsigned char>(result.back()) & 0xC0) == 0x80)
				{
					result.pop_back();
				}
			}

			return result + "...";
		}

		enum class icon { rename, remove, add };

		void draw_icon(const icon kind, const ImVec2 c, const ImU32 color)
		{
			auto* list = ImGui::GetWindowDrawList();
			constexpr auto thickness = 1.5f;

			if (kind == icon::rename)
			{
				// pencil pointing to the bottom left
				constexpr auto w = 2.4f;
				const ImVec2 n{ w * 0.7071f, w * 0.7071f };
				const ImVec2 a{ c.x - 3.0f, c.y + 3.0f };
				const ImVec2 b{ c.x + 5.5f, c.y - 5.5f };
				const ImVec2 e{ c.x + 3.0f, c.y - 3.0f };
				const ImVec2 points[] = {
					{ c.x - 6.5f, c.y + 6.5f },
					{ a.x + n.x, a.y + n.y }, { b.x + n.x, b.y + n.y },
					{ b.x - n.x, b.y - n.y }, { a.x - n.x, a.y - n.y },
				};
				list->AddPolyline(points, IM_ARRAYSIZE(points), color, ImDrawFlags_Closed, thickness);
				list->AddLine({ e.x + n.x, e.y + n.y }, { e.x - n.x, e.y - n.y }, color, thickness);
			}
			else if (kind == icon::remove)
			{
				// trash can
				list->AddLine({ c.x - 6.5f, c.y - 4.5f }, { c.x + 6.5f, c.y - 4.5f }, color, thickness);
				list->AddLine({ c.x - 2.0f, c.y - 7.0f }, { c.x + 2.0f, c.y - 7.0f }, color, thickness);
				const ImVec2 body[] = {
					{ c.x - 5.0f, c.y - 4.5f }, { c.x - 4.0f, c.y + 6.5f },
					{ c.x + 4.0f, c.y + 6.5f }, { c.x + 5.0f, c.y - 4.5f },
				};
				list->AddPolyline(body, IM_ARRAYSIZE(body), color, ImDrawFlags_None, thickness);
				list->AddLine({ c.x - 1.5f, c.y - 1.5f }, { c.x - 1.5f, c.y + 3.5f }, color, thickness);
				list->AddLine({ c.x + 1.5f, c.y - 1.5f }, { c.x + 1.5f, c.y + 3.5f }, color, thickness);
			}
			else
			{
				list->AddLine({ c.x - 5.5f, c.y }, { c.x + 5.5f, c.y }, color, 2.0f);
				list->AddLine({ c.x, c.y - 5.5f }, { c.x, c.y + 5.5f }, color, 2.0f);
			}
		}

		bool draw_button(const char* id, const ImVec2 pos, const float width, const std::string& label,
			const button_style& style, const bool enabled = true, const std::optional<icon> leading = {})
		{
			ImGui::BeginDisabled(!enabled);
			draw::button action_button(id, { width, control_height });
			const auto item = action_button.place(pos);
			ImGui::EndDisabled();

			const auto background = !enabled ? IM_COL32(255, 255, 255, 15)
				: item.hovered ? style.hovered : style.normal;
			draw::rect_filled(item.min, item.max, background, control_rounding);

			constexpr auto icon_width = 12.0f;
			constexpr auto icon_gap = 8.0f;
			const auto text = draw::text_size(fonts::font_type::bold, 15.0f, label);
			const auto content = text.x + (leading ? icon_width + icon_gap : 0.0f);
			const auto start_x = std::floor((item.min.x + item.max.x - content) * 0.5f);
			const auto mid_y = (item.min.y + item.max.y) * 0.5f;
			const auto color = enabled ? IM_COL32_WHITE : grey;

			if (leading)
			{
				draw_icon(*leading, { start_x + icon_width * 0.5f, std::floor(mid_y) + 0.5f }, color);
			}
			draw::text_centered_y(fonts::font_type::bold, 15.0f,
				start_x + (leading ? icon_width + icon_gap : 0.0f), mid_y, color, label);

			return enabled && item.clicked;
		}

		// square button with an icon, quiet until hovered
		bool draw_icon_button(const char* id, const ImVec2 pos, const icon kind, const char* tooltip,
			const button_style& hover_style, const bool enabled = true)
		{
			ImGui::BeginDisabled(!enabled);
			draw::button icon_button(id, { icon_button_size, icon_button_size });
			const auto item = icon_button.place(pos);
			ImGui::EndDisabled();

			const auto hovered = enabled && item.hovered;
			if (hovered)
			{
				draw::rect_filled(item.min, item.max, hover_style.hovered, control_rounding);
				ImGui::SetTooltip("%s", tooltip);
			}

			const auto color = !enabled ? IM_COL32(255, 255, 255, 50)
				: hovered ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 170);
			draw_icon(kind, { std::floor((item.min.x + item.max.x) * 0.5f) + 0.5f,
				std::floor((item.min.y + item.max.y) * 0.5f) + 0.5f }, color);

			return enabled && item.clicked;
		}

		// styled like the settings text fields, returns true when Enter is pressed
		bool draw_name_input(const ImVec2 pos, const float width)
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, control_rounding);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 12.0f, 9.0f });

			ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(255, 255, 255, 15));
			ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(255, 255, 255, 30));
			ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(255, 255, 255, 30));
			ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);

			if (std::exchange(focus_name, false))
			{
				ImGui::SetKeyboardFocusHere();
			}

			ImGui::SetCursorScreenPos(pos);
			ImGui::SetNextItemWidth(width);
			const auto submitted = ImGui::InputTextWithHint("##profile_name", "Profile name",
				name.data(), name.size(), ImGuiInputTextFlags_EnterReturnsTrue);

			ImGui::PopStyleColor(4);
			ImGui::PopStyleVar(3);

			return submitted;
		}

		void draw_label(const float x, const float mid_y, const std::string& title, const std::string& subtitle,
			const ImU32 subtitle_color, const float max_width)
		{
			const auto shown = fit_text(fonts::font_type::regular, 20.0f, title, max_width);
			if (subtitle.empty())
			{
				draw::text_centered_y(fonts::font_type::regular, 20.0f, x, mid_y, IM_COL32_WHITE, shown);
				return;
			}

			draw::text_centered_y(fonts::font_type::regular, 20.0f, x, mid_y - 10.0f, IM_COL32_WHITE, shown);
			draw::text_centered_y(fonts::font_type::regular, 14.0f, x, mid_y + 11.0f, subtitle_color,
				fit_text(fonts::font_type::regular, 14.0f, subtitle, max_width));
		}

		void draw_badge(const float center_x, const float mid_y, const std::string& label)
		{
			constexpr auto badge_height = 24.0f;
			const auto text = draw::text_size(fonts::font_type::bold, 13.0f, label);
			const auto width = text.x + 24.0f;
			const ImVec2 min{ std::floor(center_x - width * 0.5f), mid_y - badge_height * 0.5f };
			const ImVec2 max{ min.x + width, mid_y + badge_height * 0.5f };

			draw::rect_filled(min, max, IM_COL32(59, 130, 246, 45), badge_height * 0.5f);
			draw::rect(min, max, IM_COL32(59, 130, 246, 160), 1.0f, badge_height * 0.5f);
			draw::text_centered_y(fonts::font_type::bold, 13.0f, min.x + 12.0f, mid_y, accent, label);
		}

		void draw_row(const profiles::entry& item, const float x, const float y, const bool busy)
		{
			const ImVec2 row_min{ x, y };
			const ImVec2 row_max{ x + row_width, y + row_height };
			const auto mid_y = y + row_height * 0.5f;
			const auto control_y = mid_y - control_height * 0.5f;
			const auto left = x + row_inset;
			const auto right = row_max.x - (row_height - control_height) * 0.5f;
			const auto active = item.id == catalog.active;
			const auto this_row = editing_id == item.id;
			const auto hovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(row_min, row_max);

			if (this_row && editing == edit_mode::remove)
			{
				draw::rect_filled(row_min, row_max, IM_COL32(200, 60, 60, 30), row_rounding);
				draw::rect(row_min, row_max, IM_COL32(200, 60, 60, 120), 1.0f, row_rounding);
			}
			else if (active)
			{
				draw::rect_filled(row_min, row_max, IM_COL32(59, 130, 246, 22), row_rounding);
				draw::rect_filled({ x, y + 12.0f }, { x + 3.0f, row_max.y - 12.0f }, accent, 1.5f);
			}
			else if (hovered || this_row)
			{
				draw::rect_filled(row_min, row_max, IM_COL32(255, 255, 255, 10), row_rounding);
			}

			if (this_row && editing == edit_mode::rename)
			{
				const auto save_x = right - small_button_width * 2.0f - button_gap;
				const auto submitted = draw_name_input({ left - 4.0f, control_y }, save_x - button_gap - left + 4.0f);
				if (draw_button("##save", { save_x, control_y }, small_button_width, "SAVE", primary) || submitted)
				{
					attempt([&] { profiles::rename(item.id, name.data()); stop_edit(); });
				}
				if (draw_button("##cancel", { right - small_button_width, control_y }, small_button_width, "CANCEL", neutral))
				{
					stop_edit();
					error.clear();
				}
				return;
			}

			if (this_row && editing == edit_mode::remove)
			{
				const auto delete_x = right - small_button_width * 2.0f - button_gap;
				draw_label(left, mid_y, "Delete " + item.name + "?", "Its Steam shortcuts are removed too", amber,
					delete_x - button_gap - left);
				if (draw_button("##confirm_delete", { delete_x, control_y }, small_button_width, "DELETE", danger, !busy))
				{
					attempt([&] { profiles::remove(item.id); stop_edit(); });
				}
				if (draw_button("##cancel", { right - small_button_width, control_y }, small_button_width, "CANCEL", neutral))
				{
					stop_edit();
					error.clear();
				}
				return;
			}

			// right to left: switch (or the active badge), rename, delete
			const auto idle = editing == edit_mode::none;
			const auto switch_x = right - switch_width;
			const auto rename_x = switch_x - button_gap - icon_button_size;
			const auto delete_x = rename_x - 2.0f - icon_button_size;

			if (active)
			{
				draw_badge(switch_x + switch_width * 0.5f, mid_y, "ACTIVE");
			}
			else if (draw_button("##switch", { switch_x, control_y }, switch_width, "SWITCH", primary, idle && !busy))
			{
				attempt([&] { profiles::switch_to(item.id); });
				if (error.empty())
				{
					close();
				}
			}

			if (draw_icon_button("##rename", { rename_x, control_y }, icon::rename, "Rename", neutral, idle))
			{
				start_edit(edit_mode::rename, item.id, item.name);
			}

			// the active profile can't be deleted, switch away from it first
			if (!active && draw_icon_button("##delete", { delete_x, control_y }, icon::remove, "Delete", danger,
				idle && !busy && catalog.entries.size() > 1))
			{
				start_edit(edit_mode::remove, item.id);
			}

			draw_label(left, mid_y, item.name, {}, grey, delete_x - button_gap - left);
		}

		void draw_rows(const ImVec2 pos, const ImVec2 size, const float rows_height, const bool busy)
		{
			ImGui::SetCursorScreenPos(pos);
			ImGui::SetNextWindowContentSize({ 0.0f, rows_height });
			if (std::exchange(reset_scroll, false))
			{
				ImGui::SetNextWindowScroll({ -1.0f, 0.0f });
			}

			ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, scrollbar_size);
			ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, scrollbar_size * 0.5f);
			ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(255, 255, 255, 18));
			ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(255, 255, 255, 70));
			ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(255, 255, 255, 120));
			ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(255, 255, 255, 160));

			const ImVec2 child_size{ size.x + scrollbar_size + scrollbar_gap, size.y };
			if (ImGui::BeginChild("##profile_rows", child_size, false, ImGuiWindowFlags_NoBackground))
			{
				const auto origin = ImGui::GetCursorScreenPos();
				for (size_t i = 0; i < catalog.entries.size(); ++i)
				{
					const auto& item = catalog.entries[i];
					const auto y = origin.y + rows_padding + (row_height + row_gap) * static_cast<float>(i);

					ImGui::PushID(static_cast<int>(item.id));
					draw_row(item, origin.x, y, busy);
					ImGui::PopID();
				}
			}
			ImGui::EndChild();

			ImGui::PopStyleColor(4);
			ImGui::PopStyleVar(2);
		}

		bool draw_header(const ImVec2 popup_min)
		{
			constexpr auto close_size = 32.0f;
			const auto header_x = popup_min.x + popup_padding;
			const auto center_y = popup_min.y + header_height * 0.5f;

			draw::text_centered_y(fonts::font_type::bold, 24.0f, header_x, center_y - 10.0f, IM_COL32_WHITE, "PROFILES");
			draw::text_centered_y(fonts::font_type::regular, 15.0f, header_x, center_y + 14.0f, grey,
				"Each profile has its own launcher and game settings");

			draw::rect_filled({ popup_min.x + popup_padding, popup_min.y + header_height - 1.0f },
				{ popup_min.x + popup_width - popup_padding, popup_min.y + header_height }, separator_color);

			draw::button close_button("##close_profiles", { close_size, close_size });
			const auto close_data = close_button.place({ popup_min.x + popup_width - 20.0f - close_size,
				center_y - close_size * 0.5f });

			if (close_data.hovered)
			{
				draw::rect_filled(close_data.min, close_data.max, IM_COL32(255, 255, 255, 30), control_rounding);
			}

			const ImVec2 c{ (close_data.min.x + close_data.max.x) * 0.5f, (close_data.min.y + close_data.max.y) * 0.5f };
			draw::line({ c.x - 5, c.y - 5 }, { c.x + 5, c.y + 5 }, IM_COL32_WHITE);
			draw::line({ c.x - 5, c.y + 5 }, { c.x + 5, c.y - 5 }, IM_COL32_WHITE);

			return close_data.clicked;
		}

		std::vector<std::pair<std::string, ImU32>> get_messages(const bool busy)
		{
			std::vector<std::pair<std::string, ImU32>> messages;
			if (!error.empty())
			{
				messages.emplace_back(error, amber);
			}
			if (busy)
			{
				messages.emplace_back("Wait for the current launch or update to finish.", grey);
			}
			if (const auto& status = steam_shortcuts::status(); !status.empty())
			{
				messages.emplace_back(status, amber);
			}
			return messages;
		}

		void draw_footer(const ImVec2 min, const float max_x, const bool busy,
			const std::vector<std::pair<std::string, ImU32>>& messages)
		{
			const auto x = min.x + popup_padding;
			const auto right = max_x - popup_padding;
			const auto control_y = min.y + popup_padding * 0.5f;

			if (editing == edit_mode::create)
			{
				const auto create_x = right - small_button_width * 2.0f - button_gap;
				const auto submitted = draw_name_input({ x, control_y }, create_x - button_gap - x);
				if (draw_button("##create", { create_x, control_y }, small_button_width, "CREATE", primary) || submitted)
				{
					attempt([&]
					{
						profiles::create(name.data());
						stop_edit();
					});
				}
				if (draw_button("##cancel_create", { right - small_button_width, control_y }, small_button_width,
					"CANCEL", neutral))
				{
					stop_edit();
					error.clear();
				}
			}
			else
			{
				constexpr auto new_width = 160.0f;
				if (draw_button("##new_profile", { x, control_y }, new_width, "NEW PROFILE", neutral,
					editing == edit_mode::none && !catalog.entries.empty(), icon::add))
				{
					start_edit(edit_mode::create);
				}
				ImGui::SetItemTooltip("Copies your current settings");

				constexpr auto restart_width = 140.0f;
				if (steam_shortcuts::can_restart_steam() && draw_button("##restart_steam",
					{ right - restart_width, control_y }, restart_width, "RESTART STEAM", neutral, !busy))
				{
					steam_shortcuts::restart_steam(window::window_handle);
				}
			}

			auto message_y = control_y + control_height + popup_padding * 0.5f + message_height * 0.5f;
			for (const auto& [text, color] : messages)
			{
				draw::text_centered_y(fonts::font_type::regular, 13.0f, x, message_y, color,
					fit_text(fonts::font_type::regular, 13.0f, text, right - x));
				message_y += message_height;
			}
		}

		void draw_popup()
		{
			const auto min = ImGui::GetWindowPos();
			const ImVec2 max{ min.x + ImGui::GetWindowWidth(), min.y + ImGui::GetWindowHeight() };

			// black overlay
			draw::rect_filled(min, max, IM_COL32(0, 0, 0, 150));

			const auto busy = profiles::switching_blocked();
			const auto messages = get_messages(busy);

			constexpr auto screen_margin = 40.0f;
			const auto footer_height = footer_row_height + message_height * static_cast<float>(messages.size())
				+ (messages.empty() ? 0.0f : popup_padding * 0.5f);
			const auto row_count = static_cast<float>(std::max<size_t>(catalog.entries.size(), 1));
			const auto rows_height = rows_padding * 2.0f + row_height * row_count + row_gap * (row_count - 1.0f);
			const auto content_height = header_height + rows_height + footer_height;
			const auto popup_height = std::min(content_height, max.y - min.y - screen_margin * 2.0f);

			const ImVec2 popup_min{ std::floor((min.x + max.x - popup_width) * 0.5f),
				std::floor((min.y + max.y - popup_height) * 0.5f) };
			const ImVec2 popup_max{ popup_min.x + popup_width, popup_min.y + popup_height };

			const ImVec2 rows_min{ popup_min.x + popup_padding, popup_min.y + header_height };
			const ImVec2 rows_size{ row_width, popup_max.y - rows_min.y - footer_height };
			draw_rows(rows_min, rows_size, rows_height, busy);

			// background, drawn under the rows child window
			draw::rect_filled(popup_min, popup_max, IM_COL32(17, 24, 38, 255), 5.0f);
			draw::rect(popup_min, popup_max, title_bar::border_color, 1.0f, 5.0f);

			// separator above the footer
			const auto footer_y = popup_max.y - footer_height;
			draw::rect_filled({ rows_min.x, footer_y - 1.0f }, { rows_min.x + row_width, footer_y }, separator_color);
			draw_footer({ popup_min.x, footer_y }, popup_max.x, busy, messages);

			const auto close_clicked = draw_header(popup_min);

			// Escape backs out of an edit first, then closes like the other menus
			if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
			{
				if (editing != edit_mode::none)
				{
					stop_edit();
					error.clear();
				}
				else if (!ImGui::IsAnyItemActive())
				{
					close();
				}
			}

			if (close_clicked)
			{
				close();
			}
		}
	}

	void open()
	{
		settings::close_settings();
		visible = true;
		focus_window = true;
		reset_scroll = true;
		stop_edit();
		error.clear();

		try
		{
			refresh();
		}
		catch (const std::exception& e)
		{
			catalog = {};
			error = e.what();
		}
	}

	void draw()
	{
		if (!visible)
		{
			return;
		}

		// the title bar stays clickable, so the settings popup can replace this one
		if (settings::is_open())
		{
			close();
			return;
		}

		const auto top = title_bar::title_bar_height;
		const auto& io = ImGui::GetIO();

		ImGui::SetNextWindowPos({ 0.0f, top });
		ImGui::SetNextWindowSize({ io.DisplaySize.x, io.DisplaySize.y - top });
		if (std::exchange(focus_window, false))
		{
			ImGui::SetNextWindowFocus();
		}

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0.0f, 0.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

		constexpr auto flags =
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings;

		if (ImGui::Begin("##profiles_popup", nullptr, flags))
		{
			draw_popup();
		}

		ImGui::End();
		ImGui::PopStyleVar(2);
	}
}
