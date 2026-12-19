#include <std_include.hpp>

#include "popup.hpp"
#include "text_fit.hpp"
#include "title_bar.hpp"

#include <utils/imgui/draw.hpp>

namespace popup
{
	namespace
	{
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
			else if (kind == icon::add)
			{
				list->AddLine({ c.x - 5.5f, c.y }, { c.x + 5.5f, c.y }, color, 2.0f);
				list->AddLine({ c.x, c.y - 5.5f }, { c.x, c.y + 5.5f }, color, 2.0f);
			}
		}

		ImVec2 pixel_center(const ImVec2 min, const ImVec2 max)
		{
			return { std::floor((min.x + max.x) * 0.5f) + 0.5f, std::floor((min.y + max.y) * 0.5f) + 0.5f };
		}
	}

	bool button(const char* id, const ImVec2 pos, const float button_width, const std::string_view label,
		const button_style& style, const bool enabled, const icon leading)
	{
		ImGui::BeginDisabled(!enabled);
		draw::button action_button(id, { button_width, control_height });
		const auto item = action_button.place(pos);
		ImGui::EndDisabled();

		const auto background = !enabled ? IM_COL32(255, 255, 255, 15)
			: item.hovered ? style.hovered : style.normal;
		draw::rect_filled(item.min, item.max, background, control_rounding);

		constexpr auto icon_width = 12.0f;
		constexpr auto icon_gap = 8.0f;
		constexpr auto horizontal_padding = 12.0f;
		const auto icon_space = leading != icon::none ? icon_width + icon_gap : 0.0f;
		const auto fitted = text_fit::fit_line(fonts::font_type::bold, 15.0f, label,
			std::max(1.0f, button_width - horizontal_padding - icon_space));
		const auto start_x = std::floor((item.min.x + item.max.x - fitted.size.x - icon_space) * 0.5f);
		const auto mid_y = (item.min.y + item.max.y) * 0.5f;
		const auto color = enabled ? IM_COL32_WHITE : grey;

		draw_icon(leading, { start_x + icon_width * 0.5f, std::floor(mid_y) + 0.5f }, color);
		draw::text_centered_y(fonts::font_type::bold, fitted.font_size, start_x + icon_space, mid_y, color, fitted.text);

		return enabled && item.clicked;
	}

	bool icon_button(const char* id, const ImVec2 pos, const icon kind, const char* tooltip,
		const button_style& hover_style, const bool enabled)
	{
		ImGui::BeginDisabled(!enabled);
		draw::button square(id, { control_height, control_height });
		const auto item = square.place(pos);
		ImGui::EndDisabled();

		const auto hovered = enabled && item.hovered;
		if (hovered)
		{
			draw::rect_filled(item.min, item.max, hover_style.hovered, control_rounding);
			ImGui::SetTooltip("%s", tooltip);
		}

		const auto color = !enabled ? IM_COL32(255, 255, 255, 50)
			: hovered ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 170);
		draw_icon(kind, pixel_center(item.min, item.max), color);

		return enabled && item.clicked;
	}

	void push_field_style()
	{
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, control_rounding);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 12.0f, 9.0f });

		ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(255, 255, 255, 15));
		ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(255, 255, 255, 30));
		ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(255, 255, 255, 30));
		ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);
	}

	void pop_field_style()
	{
		ImGui::PopStyleColor(4);
		ImGui::PopStyleVar(3);
	}

	void push_scrollbar_style()
	{
		ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, scrollbar_size);
		ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, scrollbar_size * 0.5f);

		ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(255, 255, 255, 18));
		ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(255, 255, 255, 70));
		ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(255, 255, 255, 120));
		ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(255, 255, 255, 160));
	}

	void pop_scrollbar_style()
	{
		ImGui::PopStyleColor(4);
		ImGui::PopStyleVar(2);
	}

	void frame(const ImVec2 min, const ImVec2 max)
	{
		draw::rect_filled(min, max, background_color, 5.0f);
		draw::rect(min, max, title_bar::border_color, 1.0f, 5.0f);
	}

	bool header(const ImVec2 popup_min, const std::string_view title, const std::string_view subtitle,
		const ImU32 title_color)
	{
		constexpr auto close_size = 32.0f;
		const auto header_x = popup_min.x + padding;
		const auto close_x = popup_min.x + width - 20.0f - close_size;
		const auto text_max_width = std::max(1.0f, close_x - header_x - 12.0f);
		const auto center_y = popup_min.y + header_height * 0.5f;

		if (subtitle.empty())
		{
			text_fit::draw_line_centered_y(fonts::font_type::bold, 24.0f, header_x, center_y,
				text_max_width, title_color, title);
		}
		else
		{
			text_fit::draw_line_centered_y(fonts::font_type::bold, 24.0f, header_x, center_y - 10.0f,
				text_max_width, title_color, title);
			text_fit::draw_line_centered_y(fonts::font_type::regular, 15.0f, header_x, center_y + 14.0f,
				text_max_width, grey, subtitle);
		}

		draw::rect_filled({ popup_min.x + padding, popup_min.y + header_height - 1.0f },
			{ popup_min.x + width - padding, popup_min.y + header_height }, separator_color);

		draw::button close_button("##close", { close_size, close_size });
		const auto close_data = close_button.place({ close_x, center_y - close_size * 0.5f });

		if (close_data.hovered)
		{
			draw::rect_filled(close_data.min, close_data.max, IM_COL32(255, 255, 255, 30), control_rounding);
		}

		// repurposed title bar X button
		const ImVec2 c{ (close_data.min.x + close_data.max.x) * 0.5f, (close_data.min.y + close_data.max.y) * 0.5f };
		draw::line({ c.x - 5, c.y - 5 }, { c.x + 5, c.y + 5 }, IM_COL32_WHITE);
		draw::line({ c.x - 5, c.y + 5 }, { c.x + 5, c.y - 5 }, IM_COL32_WHITE);

		return close_data.clicked;
	}

	std::string fit_text(const fonts::font_type font, const float size, const std::string& text, const float max_width)
	{
		return text_fit::ellipsis_truncate(font, size, text, max_width);
	}

	void message(const float x, const float center_y, const float max_width, const ImU32 color,
		const std::string& text)
	{
		constexpr auto size = 13.0f;
		const auto fitted = text_fit::draw_line_centered_y(fonts::font_type::regular, size, x, center_y,
			max_width, color, text, 10.5f);
		text_fit::tooltip_if_truncated(fitted.truncated,
			{ x, center_y - fitted.font_size * 0.5f },
			{ x + fitted.size.x, center_y + fitted.font_size * 0.5f },
			text, max_width);
	}
}
