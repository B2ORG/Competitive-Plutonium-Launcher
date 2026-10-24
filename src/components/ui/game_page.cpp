#include <std_include.hpp>

#include "game_page.hpp"
#include "game_list.hpp"
#include "settings.hpp"
#include "resource.hpp"
#include "components/bootstrapper.hpp"

#include <utils/imgui/draw.hpp>

namespace game_page
{
	games::game* current_game = nullptr;

	namespace
	{
		constexpr auto padding = 50.0f;
		constexpr auto text_size = 55.0f;
		constexpr auto button_height = 50.0f;
		constexpr auto play_width = 175.0f;
		constexpr auto button_gap = 12.0f;
		const auto x_pos = game_list::sidebar_width + padding;

		draw::button play_button("##play", { play_width, button_height });
		draw::button settings_button("##game_settings", { button_height, button_height });

		// TODO: replace this when we get proper images
		void not_permanent_background(const ImVec2 origin, const ImVec2 size)
		{
			auto* draw_list = ImGui::GetWindowDrawList();
			const auto color = ImGui::ColorConvertU32ToFloat4(current_game->color);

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

		void draw_play_button(float buttons_y)
		{
			constexpr auto text = "PLAY";
			constexpr auto font_size = 25.0f;

			const auto button = play_button.place({ x_pos, buttons_y });
			const auto size = draw::text_size(fonts::font_type::bold, font_size, text);

			draw::rect_filled(button.min, button.max,
				button.hovered ? IM_COL32(200, 200, 200, 255) : IM_COL32_WHITE, 5.0f);

			draw::text_centered_y(fonts::font_type::bold, font_size,
				std::floor((button.min.x + button.max.x - size.x) * 0.5f),
				(button.min.y + button.max.y) * 0.5f,
				IM_COL32_BLACK, text);

			if (button.clicked)
			{
				bootstrapper::run();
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
				settings::open_game_settings(*current_game);
			}
		}

		void draw_game_info(float name_y)
		{
			auto name = current_game->name; // hello me in the future, this is an intentional copy

			std::ranges::transform(name, name.begin(), [](unsigned char c)
			{
				return std::toupper(c);
			});

			// developer
			draw::text(fonts::font_type::regular, 20.0f,
				{ x_pos, name_y - 20.0f }, IM_COL32(150, 150, 150, 255), "TREYARCH STUDIOS");

			// game name
			draw::text(fonts::font_type::regular, text_size,
				{ x_pos, name_y }, IM_COL32_WHITE, name);

			// gametype
			draw::text(fonts::font_type::bold, text_size,
				{ x_pos, name_y + text_size }, current_game->color, "ZOMBIES");
		}
	}

	void draw()
	{
		if (!current_game)
		{
			return;
		}

		const auto origin = ImGui::GetCursorScreenPos();
		const auto size = ImGui::GetContentRegionAvail();

		const auto buttons_y = origin.y + size.y - padding - button_height;
		const auto name_y = buttons_y - 10.0f - text_size * 2.0f;

		not_permanent_background(origin, size);
		draw_game_info(name_y);
		draw_play_button(buttons_y);
		draw_settings_button(buttons_y);
	}
}
