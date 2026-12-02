#include <std_include.hpp>

#include "name_prompt.hpp"
#include "title_bar.hpp"

#include "components/steam_shortcuts.hpp"

#include <utils/imgui/fonts.hpp>

namespace name_prompt
{
	namespace
	{
		constexpr auto popup_id = "##name_prompt";

		std::array<char, 512> name_buffer{};
		bool can_skip = false;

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
			ImGui::TextUnformatted("Set your in-game name");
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

			ImGui::BeginDisabled(username.empty());
			ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(37, 99, 235, 255));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(59, 130, 246, 255));
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(29, 78, 216, 255));
			const auto save_clicked = ImGui::Button("Save name", { 120.0f, 0.0f });
			ImGui::PopStyleColor(3);
			ImGui::EndDisabled();

			const auto enter_pressed = ImGui::IsKeyPressed(ImGuiKey_Enter, false)
				|| ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
			if (!username.empty() && (submitted || enter_pressed || save_clicked))
			{
				config::info.username = std::move(username);
				config::save();
				steam_shortcuts::sync();
				return true;
			}

			if (can_skip)
			{
				ImGui::SameLine();
				if (ImGui::Button("Skip", { 80.0f, 0.0f }))
				{
					config::save();
					return true;
				}
			}

			return false;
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
		ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(255, 255, 255, 35));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(255, 255, 255, 60));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(255, 255, 255, 80));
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

		ImGui::PopStyleColor(10);
		ImGui::PopStyleVar(7);
		return dismissed;
	}
}
