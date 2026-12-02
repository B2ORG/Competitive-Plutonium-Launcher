#include <std_include.hpp>

#include "name_prompt.hpp"
#include "popup.hpp"
#include "title_bar.hpp"

#include "components/window.hpp"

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

			const auto buttons = ImGui::GetCursorScreenPos();
			const auto save_clicked = popup::button("##save_name", buttons, 110.0f, "SAVE",
				popup::primary, !username.empty());
			const auto skip_clicked = can_skip
				&& popup::button("##skip_name", { buttons.x + 118.0f, buttons.y }, 90.0f, "SKIP");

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
				// the name still applies to this session
				const auto message = std::format("Your name could not be saved.\n\n{}", config::save_error());
				MessageBoxW(window::window_handle, utils::string::from_utf8(message).c_str(),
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
		ImGui::PushStyleColor(ImGuiCol_PopupBg, popup::background_color);
		ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);
		ImGui::PushStyleColor(ImGuiCol_Separator, popup::separator_color);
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
