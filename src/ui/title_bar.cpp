#include <std_include.hpp>

#include "title_bar.hpp"
#include "intro.hpp"
#include "overlay.hpp"
#include "popup.hpp"
#include "profiles.hpp"
#include "settings.hpp"
#include "text_fit.hpp"
#include "resource.hpp"

#include "components/localization.hpp"
#include "components/window.hpp"
#include "components/profiles.hpp"

#include <utils/imgui/draw.hpp>
#include <version.hpp>

namespace title_bar
{
	const float title_bar_height = 45.0f;
	const auto border_color = IM_COL32(32, 45, 71, 255);

	namespace
	{
		constexpr auto button_width = 45.0f;
		constexpr auto bar_color = IM_COL32(17, 24, 38, 255);
		constexpr auto hover_color = IM_COL32(255, 255, 255, 25);
		constexpr auto icon_color = IM_COL32_WHITE;
		constexpr auto separator_color = IM_COL32(255, 255, 255, 55);

		bool corner_button(const char* id, const float x, ImVec2& center, const bool enabled = true)
		{
			ImGui::SetCursorPos({ x, 0.0f });

			const auto is_close = !std::strcmp(id, "##close");
			ImGui::BeginDisabled(!enabled);
			const bool clicked = ImGui::InvisibleButton(id, { button_width, title_bar_height });
			ImGui::EndDisabled();

			const auto min = ImGui::GetItemRectMin();
			const auto max = ImGui::GetItemRectMax();

			// a nice lil hover effect
			if (ImGui::IsItemHovered())
			{
				const auto close_color = IM_COL32(232, 17, 35, 255);
				draw::rect_filled(min, max, is_close ? close_color : hover_color);
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			}

			center = {
				std::floor((min.x + max.x) * 0.5f) + 0.5f,
				std::floor((min.y + max.y) * 0.5f) + 0.5f
			};

			return clicked;
		}

		float draw_logo(const ImVec2& origin)
		{
			auto x = origin.x + 12.0f;
			const float mid_y = origin.y + title_bar_height * 0.5f;

			// logo
			const auto height = 29.0f;
			const auto logo_size = draw::image_height(images::get(IDR_LOGO, static_cast<int>(height)),
				{ x, mid_y - height * 0.5f }, height);
			if (logo_size.x > 0.0f)
			{
				x += logo_size.x + 5.0f;
			}

			// indicator so casuals do not get confused
			const auto label = localization::format(localization::entry::title_bar_competitive, GIT_REVISION_STR);
			draw::text_centered_y(fonts::font_type::bold, 16.0f,
				x, mid_y, icon_color, label);
			return x + draw::text_size(fonts::font_type::bold, 16.0f, label).x;
		}

		// With more than one profile, the active one is named left of the profiles button.
		// Returns where the free space of the title bar ends (screen coordinates).
		float draw_profile_name(const float buttons_x, const float center_y, const float min_x, const ImU32 color)
		{
			const auto& name = profiles::active_name();
			if (profiles::count() < 2 || name.empty())
			{
				return buttons_x;
			}

			constexpr auto size = 14.0f;
			constexpr auto max_width = 180.0f;
			const auto avail = std::max(0.0f, std::min(max_width, buttons_x - min_x - 8.0f));
			if (avail <= 0.0f)
			{
				return buttons_x;
			}

			const auto fitted = text_fit::draw_line_right_centered_y(
				fonts::font_type::bold, size, buttons_x - 4.0f, center_y, avail, color, name, 11.5f);
			const auto x = std::floor(buttons_x - 4.0f - fitted.size.x);
			text_fit::tooltip_if_truncated(fitted.truncated,
				{ x, center_y - fitted.font_size * 0.5f },
				{ x + fitted.size.x, center_y + fitted.font_size * 0.5f },
				name, max_width);
			return x - 12.0f;
		}

		float draw_top_buttons(const float win_width, const float min_x)
		{
			const float buttons_x = win_width - button_width * 2.0f;
			const auto profiles_x = buttons_x - button_width * 2.0f;
			ImVec2 c{};

			// these open popups that a running task or the intro would cover
			const auto enabled = !overlay::busy() && !intro::playing();
			const auto color = enabled ? icon_color : IM_COL32(255, 255, 255, 90);

			if (corner_button("##profiles", profiles_x, c, enabled))
			{
				profiles_ui::open();
			}
			ImGui::SetItemTooltip("%s", localization::c_str(localization::entry::title_bar_profiles_tooltip));
			draw::rect({ c.x - 9.0f, c.y - 5.0f }, { c.x + 5.0f, c.y + 8.0f }, color, 1.0f, 2.0f);
			draw::line({ c.x - 5.0f, c.y - 8.0f }, { c.x + 8.0f, c.y - 8.0f }, color);
			draw::line({ c.x + 8.0f, c.y - 8.0f }, { c.x + 8.0f, c.y + 4.0f }, color);
			draw::line({ c.x - 6.0f, c.y }, { c.x + 2.0f, c.y }, color);
			draw::line({ c.x - 6.0f, c.y + 3.0f }, { c.x, c.y + 3.0f }, color);
			const auto free_end = draw_profile_name(ImGui::GetWindowPos().x + profiles_x, c.y, min_x, color);

			// settings
			if (corner_button("##settings", buttons_x - button_width, c, enabled))
			{
				settings::open_settings();
			}

			constexpr auto icon_size = 20.0f;
			draw::image(images::get(IDR_SETTINGS_ICON, static_cast<int>(icon_size)),
				{ std::floor(c.x) - icon_size * 0.5f, std::floor(c.y) - icon_size * 0.5f },
				{ icon_size, icon_size }, color);

			// _ button
			if (corner_button("##min", buttons_x, c))
			{
				window::minimize();
			}
			draw::line({ c.x - 5, c.y }, { c.x + 5, c.y }, icon_color);

			// X button
			if (corner_button("##close", buttons_x + button_width, c))
			{
				window::close();
			}
			draw::line({ c.x - 5, c.y - 5 }, { c.x + 5, c.y + 5 }, icon_color);
			draw::line({ c.x - 5, c.y + 5 }, { c.x + 5, c.y - 5 }, icon_color);
			return free_end;
		}
	}

	void draw()
	{
		const auto origin = ImGui::GetWindowPos();
		const auto win_width = ImGui::GetWindowWidth();

		// background
		draw::rect_filled(origin, { origin.x + win_width, origin.y + title_bar_height }, bar_color);

		draw::rect_filled(
			{ origin.x, origin.y + title_bar_height - 1.0f },
			{ origin.x + win_width, origin.y + title_bar_height },
			border_color);

		const auto progress_x = draw_logo(origin) + 24.0f;
		const auto free_end = draw_top_buttons(win_width, progress_x);

		const auto buttons_x = win_width - button_width * 4.0f;
		overlay::draw_background({ progress_x, origin.y + 6.0f },
			std::min(420.0f, free_end - progress_x - 16.0f));

		// make this draggable
		window::set_draggable_region(static_cast<int>(title_bar_height), static_cast<int>(buttons_x));
	}
}
