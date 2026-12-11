#include <std_include.hpp>

#include "name_prompt.hpp"
#include "title_bar.hpp"

#include "components/steam_shortcuts.hpp"
#include "components/window.hpp"

#include <utils/imgui/draw.hpp>

namespace name_prompt
{
	namespace
	{
		constexpr auto popup_id = "##name_prompt";

		std::array<char, 512> name_buffer{};
		bool can_skip = false;

		bool draw_button(const char* label, const float width, const ImU32 normal, const ImU32 hovered,
			const bool enabled = true)
		{
			ImGui::BeginDisabled(!enabled);
			draw::button button(label, { width, 36.0f });
			const auto item = button.place(ImGui::GetCursorScreenPos());
			ImGui::EndDisabled();

			const auto background = !enabled ? IM_COL32(255, 255, 255, 15) : (item.hovered ? hovered : normal);
			draw::rect_filled(item.min, item.max, background, 6.0f);
			const auto text = draw::text_size(fonts::font_type::bold, 15.0f, label);
			draw::text_centered_y(fonts::font_type::bold, 15.0f,
				std::floor((item.min.x + item.max.x - text.x) * 0.5f),
				(item.min.y + item.max.y) * 0.5f, enabled ? IM_COL32_WHITE : IM_COL32(150, 150, 150, 255), label);
			return item.clicked;
		}

		void open()
		{
			auto username = config::info.username;
			utils::string::trim(username);
			can_skip = !username.empty();
			utils::string::copy(name_buffer.data(), name_buffer.size(), username.c_str());
			ImGui::OpenPopup(popup_id);
		}

		bool draw_content()
		{
			ImGui::PushFont(fonts::get(fonts::font_type::bold), 24.0f);
			ImGui::TextUnformatted("SET YOUR IN-GAME NAME");
			ImGui::PopFont();
			ImGui::Separator();

			if (ImGui::IsWindowAppearing())
			{
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(-FLT_MIN);
			constexpr auto input_flags = ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue;
			const auto submitted = ImGui::InputTextWithHint("##in_game_name", "Enter a name",
				name_buffer.data(), name_buffer.size(), input_flags);

			std::string username = name_buffer.data();
			utils::string::trim(username);

			const auto save_clicked = draw_button("SAVE", 110.0f,
				IM_COL32(59, 130, 246, 200), IM_COL32(88, 152, 255, 255), !username.empty());
			bool skip_clicked = false;
			if (can_skip)
			{
				ImGui::SameLine();
				skip_clicked = draw_button("SKIP", 90.0f, IM_COL32(255, 255, 255, 35), IM_COL32(255, 255, 255, 60));
			}

			const auto enter_pressed = ImGui::IsKeyPressed(ImGuiKey_Enter, false)
				|| ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
			const auto save = !username.empty() && (submitted || enter_pressed || save_clicked);
			if (!save && !skip_clicked)
			{
				return false;
			}

			if (save)
			{
				config::info.username = std::move(username);
			}
			if (!config::save())
			{
				MessageBoxW(window::window_handle, L"Your name could not be saved.",
					L"In-game name", MB_OK | MB_ICONWARNING);
			}
			else if (save)
			{
				steam_shortcuts::sync();
			}
			return true;
		}
	}

	bool draw()
	{
		if (!ImGui::IsPopupOpen(popup_id))
		{
			open();
		}

		const auto size = ImGui::GetIO().DisplaySize;
		const auto top = title_bar::title_bar_height;
		ImGui::SetNextWindowPos({ size.x * 0.5f, (size.y + top) * 0.5f }, ImGuiCond_Always, { 0.5f, 0.5f });
		ImGui::SetNextWindowSize({ std::min(420.0f, size.x - 24.0f), 0.0f });

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 28.0f, 24.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 8.0f, 14.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 12.0f, 9.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(17, 24, 38, 255));
		ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);
		ImGui::PushStyleColor(ImGuiCol_Separator, IM_COL32(255, 255, 255, 25));
		ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(255, 255, 255, 15));
		ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(255, 255, 255, 30));
		ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(255, 255, 255, 30));
		ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 150));

		bool dismissed = false;
		constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
		if (ImGui::BeginPopupModal(popup_id, nullptr, flags))
		{
			dismissed = draw_content();
			if (dismissed)
			{
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		ImGui::PopStyleColor(7);
		ImGui::PopStyleVar(7);
		return dismissed;
	}
}
