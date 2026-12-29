#include <std_include.hpp>

#include "game_page.hpp"
#include "game_list.hpp"
#include "overlay.hpp"
#include "settings.hpp"
#include "text_fit.hpp"
#include "tools_list.hpp"
#include "resource.hpp"
#include "components/bootstrapper.hpp"
#include "components/localization.hpp"
#include "components/tools.hpp"
#include "components/updater.hpp"

#include <utils/imgui/draw.hpp>
#include <utils/plutonium.hpp>

namespace game_page
{
	namespace
	{
		constexpr auto padding = 50.0f;
		constexpr auto text_size = 55.0f;
		constexpr auto button_height = 50.0f;
		constexpr auto play_width = 175.0f;
		constexpr auto button_gap = 12.0f;
		constexpr auto twitch_button_height = 38.0f;
		constexpr auto twitch_button_padding = 20.0f;
		constexpr auto twitch_font_size = 16.0f;
		const auto x_pos = game_list::sidebar_width + padding;

		draw::button play_button("##play", { play_width, button_height });
		draw::button settings_button("##game_settings", { button_height, button_height });

		// TODO: replace this when we get proper images
		void not_permanent_background(const ImVec2 origin, const ImVec2 size)
		{
			auto* draw_list = ImGui::GetWindowDrawList();
			const auto color = ImGui::ColorConvertU32ToFloat4(launcher::get()->current_game_->color);

			constexpr auto spacing = 25.0f;
			constexpr auto dot_radius = 1.0f;
			constexpr auto glow_radius = 3.0f;

			const auto buttons_y = origin.y + size.y - padding - button_height;
			const auto name_y = buttons_y - 10.0f - text_size * 2.0f;

			const ImVec2 info_min = { x_pos - 30.0f, name_y - 35.0f };
			const ImVec2 info_max = { x_pos + 175.0f, buttons_y + button_height + 25.0f };

			const auto smoothstep = [](float min, float max, float value)
			{
				const auto t = std::clamp((value - min) / (max - min), 0.0f, 1.0f);
				return t * t * (3.0f - 2.0f * t);
			};

			draw_list->PushClipRect(origin, { origin.x + size.x, origin.y + size.y }, true);

			// up/down
			for (auto y = origin.y + 10.0f; y < origin.y + size.y; y += spacing)
			{
				// left/right
				for (auto x = origin.x + 10.0f; x < origin.x + size.x; x += spacing)
				{
					const ImVec2 pos = { x, y };

					const auto dx = std::max({ info_min.x - x, 0.0f, x - info_max.x });
					const auto dy = std::max({ info_min.y - y, 0.0f, y - info_max.y });
					const auto distance = std::sqrt(dx * dx + dy * dy);
					const auto ui_fade = smoothstep(0.0f, 150.0f, distance);

					const auto horizontal = (x - origin.x) / size.x;
					const auto vertical = (y - origin.y) / size.y;
					const auto diagonal = (vertical + 1.0f - horizontal) * 0.5f;
					const auto fade = ui_fade * (1.0f - smoothstep(0.15f, 1.0f, diagonal));

					// literally had invisible dots
					if (fade < 0.015f)
					{
						continue;
					}

					// i miss vec3_t
					const auto r = static_cast<int>(color.x * 255.0f);
					const auto g = static_cast<int>(color.y * 255.0f);
					const auto b = static_cast<int>(color.z * 255.0f);

					draw_list->AddCircleFilled(
						pos, glow_radius,
						IM_COL32(r, g, b, static_cast<int>(fade * 30.0f)), 12);

					draw_list->AddCircleFilled(
						pos, dot_radius,
						IM_COL32(r, g, b, static_cast<int>(fade * 110.0f)), 8);
				}
			}

			draw_list->PopClipRect();
		}

		void draw_play_button(const float buttons_y, const float max_status_width)
		{
			const auto* path_error = utils::plutonium::install_path_error();
#ifdef CPL_MANIFEST_TOOLS
			const bool checking = !path_error && launcher::get()->checking_updates();
#else
			constexpr bool checking = false;
#endif
			const bool disabled = checking || path_error || updater::pluto::updating() || overlay::busy();
			const bool failed = updater::pluto::failed();
			const bool retry_only = !path_error && failed && !bootstrapper::can_launch(*launcher::get()->current_game_);
			const auto text = localization::get(checking ? localization::entry::tools_list_checking
				: retry_only ? localization::entry::game_page_retry_update : localization::entry::game_page_play);
			const auto font_size = checking || retry_only ? 18.0f : 25.0f;

			ImGui::BeginDisabled(disabled);
			const auto button = play_button.place({ x_pos, buttons_y });
			ImGui::EndDisabled();
			const auto background = disabled ? IM_COL32(100, 106, 116, 255)
				: button.hovered ? IM_COL32(200, 200, 200, 255) : IM_COL32_WHITE;

			draw::rect_filled(button.min, button.max, background, 5.0f);

			text_fit::draw_line_centered(fonts::font_type::bold, font_size,
				button.min.x + 10.0f, (button.min.y + button.max.y) * 0.5f,
				play_width - 20.0f, IM_COL32_BLACK, text);

			const bool requested = button.clicked && !disabled;
			if (requested && retry_only)
			{
				updater::pluto::start();
			}
#ifdef CPL_MANIFEST_TOOLS
			if (tools_list::confirm_play(requested && !retry_only, !disabled && !retry_only))
#else
			if (requested && !retry_only)
#endif
			{
				bootstrapper::run();
			}

			const auto status_y = buttons_y + button_height + 8.0f;
#ifdef CPL_MANIFEST_TOOLS
			// The relevant patch can be in another category or below the scroll area.
			if (!path_error && !retry_only && tools::has_patch_update(launcher::get()->current_game_->id))
			{
				const auto notice_y = status_y + (failed && !checking ? 21.0f : 0.0f);
				text_fit::draw_line(fonts::font_type::bold, 16.0f, { x_pos, notice_y }, max_status_width,
					IM_COL32(255, 190, 90, 255), localization::get(localization::entry::game_page_patch_update));
			}
#endif
			if (path_error || (failed && !checking))
			{
				const auto status = path_error ? std::string_view{ path_error }
					: localization::get(updater::pluto::needs_recovery()
						? localization::entry::game_page_recovery_incomplete
						: !launcher::get()->online_
							? localization::entry::game_page_needs_internet
							: localization::entry::game_page_update_failed);

				const auto show_small_retry = !path_error && !retry_only;
				const auto* retry_small_label = localization::c_str(localization::entry::game_page_retry_update_small);
				const auto retry_small_reserve = show_small_retry
					? ImGui::CalcTextSize(retry_small_label).x + ImGui::GetStyle().FramePadding.x * 2.0f + 10.0f
					: 0.0f;
				const auto available_status_width = std::max(80.0f, max_status_width - retry_small_reserve);

				const auto fitted = text_fit::draw_line(fonts::font_type::regular, 16.0f,
					{ x_pos, status_y }, available_status_width, IM_COL32(255, 190, 90, 255), status, 12.0f);
				text_fit::tooltip_if_truncated(fitted.truncated,
					{ x_pos, status_y }, { x_pos + fitted.size.x, status_y + fitted.font_size },
					status, available_status_width);

				if (show_small_retry)
				{
					ImGui::SetCursorScreenPos({ x_pos + fitted.size.x + 10.0f, status_y });
					ImGui::BeginDisabled(disabled);
					if (ImGui::SmallButton(retry_small_label))
					{
						updater::pluto::start();
					}
					ImGui::EndDisabled();
				}
			}
		}

		void draw_settings_button(float buttons_y)
		{
			constexpr auto icon_size = 24.0f;

			const auto button = settings_button.place({ x_pos + play_width + button_gap, buttons_y });

			draw::rect_filled(button.min, button.max,
				button.hovered ? IM_COL32(255, 255, 255, 60) : IM_COL32(255, 255, 255, 35), 5.0f);

			draw::image(images::get(IDR_SETTINGS_ICON, static_cast<int>(icon_size)),
				{ (button.min.x + button.max.x - icon_size) * 0.5f, (button.min.y + button.max.y - icon_size) * 0.5f },
				{ icon_size, icon_size });

			if (button.clicked)
			{
				settings::open_game_settings(*launcher::get()->current_game_);
			}
		}

		float twitch_button_width(const float max_width)
		{
			const auto label = localization::get(localization::entry::game_page_watch_competitive);
			return std::min(max_width, draw::text_size(fonts::font_type::bold, twitch_font_size, label).x
				+ twitch_button_padding * 2.0f);
		}

		void draw_twitch_button(const ImVec2 pos, const float width, const std::wstring& url)
		{
			const auto label = localization::get(localization::entry::game_page_watch_competitive);
			draw::button twitch_button("##twitch_category", { width, twitch_button_height });
			const auto button = twitch_button.place(pos);

			draw::rect_filled(button.min, button.max,
				button.hovered ? IM_COL32(119, 62, 215, 255) : IM_COL32(105, 47, 199, 255), 5.0f);
			text_fit::draw_line_centered(fonts::font_type::bold, twitch_font_size,
				button.min.x + 10.0f, (button.min.y + button.max.y) * 0.5f,
				std::max(1.0f, width - 20.0f), IM_COL32_WHITE, label);

			if (button.clicked && url.starts_with(L"https://"))
			{
				ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			}
		}

		void draw_game_info(const float name_y, const float max_width)
		{
			auto* game = launcher::get()->current_game_;

			// developer
			text_fit::draw_line(fonts::font_type::regular, 20.0f,
				{ x_pos, name_y - 20.0f }, max_width, IM_COL32(150, 150, 150, 255), "TREYARCH STUDIOS");

			// game name
			text_fit::draw_line(fonts::font_type::regular, text_size,
				{ x_pos, name_y }, max_width, IM_COL32_WHITE, utils::string::to_upper(game->name), 34.0f);

			// gametype
			text_fit::draw_line(fonts::font_type::bold, text_size,
				{ x_pos, name_y + text_size }, max_width, game->color,
				localization::get(localization::entry::game_page_zombies), 34.0f);
		}
	}

	void draw()
	{
		const auto* game = launcher::get()->current_game_;
		if (!game)
		{
			return;
		}

		const auto origin = ImGui::GetCursorScreenPos();
		const auto size = ImGui::GetContentRegionAvail();

		const auto buttons_y = origin.y + size.y - padding - button_height;
		const auto name_y = buttons_y - 10.0f - text_size * 2.0f;

		// bottom right corner, level with the bottom of the play button
		const auto right = origin.x + size.x - padding;
		const auto bottom = origin.y + size.y - padding;
		const auto settings_right = x_pos + play_width + button_gap + button_height;
		const auto max_twitch_width = std::max(120.0f, right - settings_right - 24.0f);
		const auto twitch_w = twitch_button_width(max_twitch_width);
		const ImVec2 twitch_pos{ right - twitch_w, bottom - twitch_button_height };

		const ImVec2 tools_pos{ right - tools_list::panel_width, origin.y + padding };

		not_permanent_background(origin, size);
		draw_game_info(name_y, std::max(160.0f, tools_pos.x - x_pos - 24.0f));
		draw_play_button(buttons_y, std::max(160.0f, twitch_pos.x - x_pos - 16.0f));
		draw_settings_button(buttons_y);
		draw_twitch_button(twitch_pos, twitch_w, game->twitch_category_url);

		// Offline, installed tools can still be removed and kept or cached copies installed.
		// The tools panel keeps its top right spot and stops above the twitch button.
		tools_list::draw(tools_pos, twitch_pos.y - button_gap - tools_pos.y);
	}
}
