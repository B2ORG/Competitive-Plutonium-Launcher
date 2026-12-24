#include <std_include.hpp>

#include "profiles.hpp"
#include "popup.hpp"
#include "reporter.hpp"
#include "settings.hpp"
#include "text_fit.hpp"
#include "title_bar.hpp"

#include <components/localization.hpp>
#include <components/profiles.hpp>
#include <components/steam_shortcuts.hpp>
#include <components/window.hpp>
#include <ui/overlay.hpp>
#include <utils/imgui/draw.hpp>

namespace profiles_ui
{
	namespace
	{
		using popup::control_height;
		using popup::grey;
		using popup::amber;
		using popup::accent;

		constexpr auto row_height = 56.0f;
		constexpr auto row_gap = 4.0f;
		constexpr auto row_inset = 14.0f;
		constexpr auto row_rounding = 6.0f;
		constexpr auto row_width = popup::content_width;
		constexpr auto rows_padding = 12.0f;

		constexpr auto button_gap = 8.0f;
		constexpr auto small_button_width = 86.0f;
		constexpr auto switch_width = 96.0f;
		constexpr auto icon_button_size = control_height;

		constexpr auto footer_row_height = control_height + popup::padding;
		constexpr auto message_height = 22.0f;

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

		// Row buttons only record what was clicked. The action runs after the rows are drawn,
		// because it reloads the catalog the rows are iterating.
		enum class row_action { none, rename, remove, switch_to };
		row_action pending_action = row_action::none;
		unsigned int pending_id = 0;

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

		// styled like the settings text fields, returns true when Enter is pressed
		bool draw_name_input(const ImVec2 pos, const float width)
		{
			popup::push_field_style();
			if (std::exchange(focus_name, false))
			{
				ImGui::SetKeyboardFocusHere();
			}

			ImGui::SetCursorScreenPos(pos);
			ImGui::SetNextItemWidth(width);
			const auto submitted = ImGui::InputTextWithHint("##profile_name",
				localization::c_str(localization::entry::profiles_ui_name_hint),
				name.data(), name.size(), ImGuiInputTextFlags_EnterReturnsTrue);
			popup::pop_field_style();

			return submitted;
		}

		void draw_label(const float x, const float mid_y, const std::string& title, const std::string& subtitle,
			const ImU32 subtitle_color, const float max_width)
		{
			if (subtitle.empty())
			{
				const auto fitted = text_fit::draw_line_centered_y(
					fonts::font_type::regular, 20.0f, x, mid_y, max_width, IM_COL32_WHITE, title);
				text_fit::tooltip_if_truncated(fitted.truncated,
					{ x, mid_y - fitted.font_size * 0.5f },
					{ x + fitted.size.x, mid_y + fitted.font_size * 0.5f },
					title, max_width);
				return;
			}

			const auto title_fit = text_fit::draw_line_centered_y(
				fonts::font_type::regular, 20.0f, x, mid_y - 10.0f, max_width, IM_COL32_WHITE, title);
			const auto sub_fit = text_fit::draw_line_centered_y(
				fonts::font_type::regular, 14.0f, x, mid_y + 11.0f, max_width, subtitle_color, subtitle);
			text_fit::tooltip_if_truncated(title_fit.truncated,
				{ x, mid_y - 10.0f - title_fit.font_size * 0.5f },
				{ x + title_fit.size.x, mid_y - 10.0f + title_fit.font_size * 0.5f },
				title, max_width);
			text_fit::tooltip_if_truncated(sub_fit.truncated,
				{ x, mid_y + 11.0f - sub_fit.font_size * 0.5f },
				{ x + sub_fit.size.x, mid_y + 11.0f + sub_fit.font_size * 0.5f },
				subtitle, max_width);
		}

		void draw_badge(const float center_x, const float mid_y, const std::string_view label)
		{
			constexpr auto badge_height = 24.0f;
			constexpr auto horizontal_padding = 24.0f;
			const auto fitted = text_fit::fit_line(fonts::font_type::bold, 13.0f, label,
				std::max(1.0f, switch_width - horizontal_padding));
			const auto width = std::min(switch_width, fitted.size.x + horizontal_padding);
			const ImVec2 min{ std::floor(center_x - width * 0.5f), mid_y - badge_height * 0.5f };
			const ImVec2 max{ min.x + width, mid_y + badge_height * 0.5f };

			draw::rect_filled(min, max, IM_COL32(59, 130, 246, 45), badge_height * 0.5f);
			draw::rect(min, max, IM_COL32(59, 130, 246, 160), 1.0f, badge_height * 0.5f);
			draw::text_centered_y(fonts::font_type::bold, fitted.font_size,
				std::floor((min.x + max.x - fitted.size.x) * 0.5f), mid_y, accent, fitted.text);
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
				if (popup::button("##save", { save_x, control_y }, small_button_width,
					localization::get(localization::entry::profiles_ui_save), popup::primary) || submitted)
				{
					pending_action = row_action::rename;
					pending_id = item.id;
				}
				if (popup::button("##cancel", { right - small_button_width, control_y }, small_button_width,
					localization::get(localization::entry::profiles_ui_cancel), popup::neutral))
				{
					stop_edit();
					error.clear();
				}
				return;
			}

			if (this_row && editing == edit_mode::remove)
			{
				const auto delete_x = right - small_button_width * 2.0f - button_gap;
				draw_label(left, mid_y,
					localization::format(localization::entry::profiles_ui_delete_confirm, item.name),
					std::string{ localization::get(localization::entry::profiles_ui_delete_shortcuts_note) },
					amber, delete_x - button_gap - left);
				if (popup::button("##confirm_delete", { delete_x, control_y }, small_button_width,
					localization::get(localization::entry::profiles_ui_delete), popup::danger, !busy))
				{
					pending_action = row_action::remove;
					pending_id = item.id;
				}
				if (popup::button("##cancel", { right - small_button_width, control_y }, small_button_width,
					localization::get(localization::entry::profiles_ui_cancel), popup::neutral))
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
				draw_badge(switch_x + switch_width * 0.5f, mid_y,
					localization::get(localization::entry::profiles_ui_active));
			}
			else if (popup::button("##switch", { switch_x, control_y }, switch_width,
				localization::get(localization::entry::profiles_ui_switch), popup::primary, idle && !busy))
			{
				pending_action = row_action::switch_to;
				pending_id = item.id;
			}

			if (popup::icon_button("##rename", { rename_x, control_y }, popup::icon::rename,
				localization::c_str(localization::entry::profiles_ui_rename_tooltip), popup::neutral, idle))
			{
				start_edit(edit_mode::rename, item.id, item.name);
			}

			// the active profile can't be deleted, switch away from it first
			if (!active && popup::icon_button("##delete", { delete_x, control_y }, popup::icon::remove,
				localization::c_str(localization::entry::profiles_ui_delete_tooltip), popup::danger,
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

			popup::push_scrollbar_style();
			const ImVec2 child_size{ size.x + popup::scrollbar_size + popup::scrollbar_gap, size.y };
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
			popup::pop_scrollbar_style();
		}

		void run_pending_action()
		{
			const auto action = std::exchange(pending_action, row_action::none);
			const auto id = pending_id;

			switch (action)
			{
			case row_action::rename:
				attempt([&] { profiles::rename(id, name.data()); stop_edit(); });
				break;
			case row_action::remove:
				attempt([&] { profiles::remove(id); stop_edit(); });
				break;
			case row_action::switch_to:
				attempt([&] { profiles::switch_to(id); });
				if (error.empty())
				{
					close();
				}
				break;
			case row_action::none:
				break;
			}
		}

		std::vector<std::pair<std::string, ImU32>> get_messages(const bool busy)
		{
			std::vector<std::pair<std::string, ImU32>> messages;
			if (!error.empty())
			{
				messages.emplace_back(error, amber);
			}
			if (const auto& notice = profiles::load_notice(); !notice.empty())
			{
				messages.emplace_back(notice, amber);
			}
			if (busy)
			{
				messages.emplace_back(localization::get(localization::entry::profiles_ui_busy_notice), grey);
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
			const auto x = min.x + popup::padding;
			const auto right = max_x - popup::padding;
			const auto control_y = min.y + popup::padding * 0.5f;

			if (editing == edit_mode::create)
			{
				const auto create_x = right - small_button_width * 2.0f - button_gap;
				const auto submitted = draw_name_input({ x, control_y }, create_x - button_gap - x);
				if (popup::button("##create", { create_x, control_y }, small_button_width,
					localization::get(localization::entry::profiles_ui_create), popup::primary) || submitted)
				{
					attempt([&]
					{
						profiles::create(name.data());
						stop_edit();
					});
				}
				if (popup::button("##cancel_create", { right - small_button_width, control_y }, small_button_width,
					localization::get(localization::entry::profiles_ui_cancel), popup::neutral))
				{
					stop_edit();
					error.clear();
				}
			}
			else
			{
				constexpr auto new_width = 160.0f;
				if (popup::button("##new_profile", { x, control_y }, new_width,
					localization::get(localization::entry::profiles_ui_new_profile), popup::neutral,
					editing == edit_mode::none && !catalog.entries.empty(), popup::icon::add))
				{
					start_edit(edit_mode::create);
				}
				ImGui::SetItemTooltip("%s", localization::c_str(localization::entry::profiles_ui_new_profile_tooltip));

				const auto restart_label = localization::get(localization::entry::profiles_ui_restart_steam);
				const auto max_restart_width = std::max(140.0f, right - x - new_width - 12.0f);
				const auto restart_width = std::clamp(
					draw::text_size(fonts::font_type::bold, 15.0f, restart_label).x + 24.0f, 140.0f, max_restart_width);
				if (steam_shortcuts::can_restart_steam() && popup::button("##restart_steam",
					{ right - restart_width, control_y }, restart_width, restart_label, popup::neutral, !busy))
				{
					steam_shortcuts::restart_steam(window::window_handle);
				}
			}

			auto message_y = control_y + control_height + popup::padding * 0.5f + message_height * 0.5f;
			for (const auto& [text, color] : messages)
			{
				popup::message(x, message_y, right - x, color, text);
				message_y += message_height;
			}
		}

		void draw_popup()
		{
			const auto min = ImGui::GetWindowPos();
			const ImVec2 max{ min.x + ImGui::GetWindowWidth(), min.y + ImGui::GetWindowHeight() };

			// black overlay
			draw::rect_filled(min, max, popup::overlay_color);

			const auto busy = profiles::switching_blocked();
			const auto messages = get_messages(busy);

			constexpr auto screen_margin = 40.0f;
			const auto footer_height = footer_row_height + message_height * static_cast<float>(messages.size())
				+ (messages.empty() ? 0.0f : popup::padding * 0.5f);
			const auto row_count = static_cast<float>(std::max<size_t>(catalog.entries.size(), 1));
			const auto rows_height = rows_padding * 2.0f + row_height * row_count + row_gap * (row_count - 1.0f);
			const auto content_height = popup::header_height + rows_height + footer_height;
			const auto popup_height = std::min(content_height, max.y - min.y - screen_margin * 2.0f);

			const ImVec2 popup_min{ std::floor((min.x + max.x - popup::width) * 0.5f),
				std::floor((min.y + max.y - popup_height) * 0.5f) };
			const ImVec2 popup_max{ popup_min.x + popup::width, popup_min.y + popup_height };

			const ImVec2 rows_min{ popup_min.x + popup::padding, popup_min.y + popup::header_height };
			const ImVec2 rows_size{ row_width, popup_max.y - rows_min.y - footer_height };
			draw_rows(rows_min, rows_size, rows_height, busy);
			run_pending_action();

			// background, drawn under the rows child window
			popup::frame(popup_min, popup_max);

			// separator above the footer
			const auto footer_y = popup_max.y - footer_height;
			draw::rect_filled({ rows_min.x, footer_y - 1.0f }, { rows_min.x + row_width, footer_y }, popup::separator_color);
			draw_footer({ popup_min.x, footer_y }, popup_max.x, busy, messages);

			const auto close_clicked = popup::header(popup_min,
				localization::get(localization::entry::profiles_ui_title),
				localization::get(localization::entry::profiles_ui_subtitle));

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
		reporter_ui::close();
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
		// a recovered profile list asks the player to check the names, so show it once
		static auto notice_shown = false;
		if (!visible && !notice_shown && !profiles::load_notice().empty() && !overlay::busy())
		{
			notice_shown = true;
			open();
		}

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

		// a launch or update shows its progress instead, the popup comes back afterwards
		if (overlay::busy())
		{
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
