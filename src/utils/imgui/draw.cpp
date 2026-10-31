#include <std_include.hpp>

#include "draw.hpp"

namespace draw
{
	namespace
	{
		ImDrawList* draw_list()
		{
			return ImGui::GetWindowDrawList();
		}
	}

	button::result button::place(const ImVec2& pos)
	{
		ImGui::SetCursorScreenPos(pos);

		const auto clicked = ImGui::InvisibleButton(this->id_, this->size_);
		const auto hovered = ImGui::IsItemHovered();

		if (hovered)
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
		}

		return
		{
			clicked,
			hovered,
			ImGui::GetItemRectMin(),
			ImGui::GetItemRectMax()
		};
	}

	void line(const ImVec2 from, const ImVec2 to, const ImU32 color, const float thickness)
	{
		draw_list()->AddLine(from, to, color, thickness);
	}

	void rect(const ImVec2 min, const ImVec2 max, const ImU32 color, const float thickness, const float rounding)
	{
		draw_list()->AddRect(min, max, color, rounding, 0, thickness);
	}

	void rect_filled(const ImVec2 min, const ImVec2 max, const ImU32 color, const float rounding)
	{
		draw_list()->AddRectFilled(min, max, color, rounding);
	}

	void text(const fonts::font_type font, const float size, const ImVec2 pos, const ImU32 color, const std::string_view str)
	{
		draw_list()->AddText(fonts::get(font), size, pos, color, str.data(), str.data() + str.size());
	}

	void text_centered_y(const fonts::font_type font, const float size, const float x, const float center_y,
		const ImU32 color, const std::string_view str)
	{
		text(font, size, { x, center_y - size * 0.5f }, color, str);
	}

	ImVec2 text_size(const fonts::font_type font, const float size, const std::string_view str)
	{
		return fonts::get(font)->CalcTextSizeA(size, FLT_MAX, 0.0f, str.data(), str.data() + str.size());
	}

	void image(const images::texture_t& tex, const ImVec2 pos, const ImVec2 size, const ImU32 tint)
	{
		if (!tex)
		{
			return;
		}

		const ImVec2 min{ std::round(pos.x), std::round(pos.y) };
		const ImVec2 max{ min.x + std::round(size.x), min.y + std::round(size.y) };

		draw_list()->AddImage(tex.id, min, max, { 0.0f, 0.0f }, { 1.0f, 1.0f }, tint);
	}

	void image_rounded(const images::texture_t& tex, const ImVec2 pos, const ImVec2 size, const float rounding, const ImU32 tint)
	{
		if (!tex)
		{
			return;
		}

		const ImVec2 min{ std::round(pos.x), std::round(pos.y) };
		const ImVec2 max{ min.x + std::round(size.x), min.y + std::round(size.y) };

		draw_list()->AddImageRounded(tex.id, min, max, { 0.0f, 0.0f }, { 1.0f, 1.0f }, tint, rounding);
	}

	ImVec2 image_height(const images::texture_t& tex, const ImVec2 pos, const float height, const ImU32 tint)
	{
		if (!tex)
		{
			return {};
		}

		const ImVec2 size{
			std::round(height * static_cast<float>(tex.width) / static_cast<float>(tex.height)),
			std::round(height)
		};

		image(tex, pos, size, tint);
		return size;
	}
}
