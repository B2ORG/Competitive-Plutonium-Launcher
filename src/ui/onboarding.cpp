#include <std_include.hpp>

#include "onboarding.hpp"
#include "popup.hpp"
#include "text_fit.hpp"
#include "title_bar.hpp"

#include "components/localization.hpp"
#include "components/steam_shortcuts.hpp"
#include "components/window.hpp"

#include <utils/imgui/fonts.hpp>

namespace onboarding
{
	namespace
	{
		constexpr auto popup_id = "##onboarding";
		enum class step { inactive, language, name };
		step current = step::inactive;

		std::array<char, 512> name_buffer{};
		bool can_skip = false;
		bool show_language = false;
		bool focus_name = false;

		void draw_title(const localization::entry label)
		{
			const auto title = text_fit::fit_line(fonts::font_type::bold, 24.0f,
				localization::get(label),
				std::max(1.0f, ImGui::GetContentRegionAvail().x));
			ImGui::PushFont(fonts::get(fonts::font_type::bold), title.font_size);
			ImGui::TextUnformatted(title.text.data(), title.text.data() + title.text.size());
			ImGui::PopFont();
			ImGui::Separator();
		}

		void draw_language()
		{
			draw_title(localization::entry::onboarding_language);
			const auto width = ImGui::GetContentRegionAvail().x;
			for (int i = 0; i < static_cast<int>(localization::language::count); ++i)
			{
				const auto lang = static_cast<localization::language>(i);
				const auto& style = lang == localization::current() ? popup::primary : popup::neutral;
				ImGui::PushID(i);
				const auto selected = popup::button("##language", ImGui::GetCursorScreenPos(), width,
					localization::language_display_name(lang), style);
				ImGui::PopID();
				if (selected)
				{
					localization::set_language(lang);
					current = step::name;
					focus_name = true;
				}
			}
		}

		bool draw_name()
		{
			draw_title(localization::entry::name_prompt_title);
			if (std::exchange(focus_name, false) || ImGui::IsWindowAppearing())
			{
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(-FLT_MIN);
			constexpr auto input_flags = ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue;
			const auto submitted = ImGui::InputTextWithHint("##in_game_name",
				localization::c_str(localization::entry::name_prompt_hint),
				name_buffer.data(), name_buffer.size(), input_flags);

			std::string username = name_buffer.data();
			utils::string::trim(username);

			const auto buttons = ImGui::GetCursorScreenPos();
			const auto gap = ImGui::GetStyle().ItemSpacing.x;
			const auto width = (ImGui::GetContentRegionAvail().x - 2.0f * gap) / 3.0f;
			const auto save_clicked = popup::button("##save_name", buttons, width,
				localization::get(localization::entry::name_prompt_save), popup::primary, !username.empty());
			const auto skip_clicked = can_skip
				&& popup::button("##skip_name", { buttons.x + width + gap, buttons.y }, width,
					localization::get(localization::entry::name_prompt_skip));

			if (show_language && popup::button("##back", { buttons.x + 2.0f * (width + gap), buttons.y }, width,
				localization::get(localization::entry::onboarding_back)))
			{
				current = step::language;
				return false;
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
			return true;
		}

		void finish()
		{
			if (show_language)
			{
				config::info.language = localization::language_code(localization::current());
			}
			if (!config::save())
			{
				// the selection still applies to this session
				const auto message = localization::format_wide(
					localization::entry::settings_save_error, config::save_error());
				MessageBoxW(window::window_handle, message.c_str(),
					localization::get_wide(localization::entry::settings_dialog_title).c_str(),
					MB_OK | MB_ICONWARNING);
			}
			else
			{
				steam_shortcuts::sync();
			}
			current = step::inactive;
		}
	}

	void begin(const bool first_start)
	{
		auto username = config::info.username;
		utils::string::trim(username);
		can_skip = !username.empty();
		show_language = first_start || config::info.language.empty();
		current = show_language ? step::language : step::name;
		if (!show_language && can_skip)
		{
			current = step::inactive;
			return;
		}
		focus_name = true;
		utils::string::copy(name_buffer.data(), name_buffer.size(), username.c_str());
	}

	bool pending()
	{
		return current != step::inactive;
	}

	void draw()
	{
		if (!ImGui::IsPopupOpen(popup_id))
		{
			ImGui::OpenPopup(popup_id);
		}

		const auto size = ImGui::GetIO().DisplaySize;
		const auto top = title_bar::title_bar_height;
		ImGui::SetNextWindowPos({ size.x * 0.5f, (size.y + top) * 0.5f }, ImGuiCond_Always, { 0.5f, 0.5f });
		ImGui::SetNextWindowSize({ std::min(420.0f, size.x - 24.0f), 0.0f });

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 28.0f, 24.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 8.0f, 14.0f });
		ImGui::PushStyleColor(ImGuiCol_PopupBg, popup::background_color);
		ImGui::PushStyleColor(ImGuiCol_Separator, popup::separator_color);
		ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, popup::overlay_color);
		// also gives the window its border color
		popup::push_field_style();

		constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
		if (ImGui::BeginPopupModal(popup_id, nullptr, flags))
		{
			if (current == step::language)
			{
				draw_language();
			}
			else if (draw_name())
			{
				finish();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		popup::pop_field_style();
		ImGui::PopStyleColor(3);
		ImGui::PopStyleVar(4);
	}
}
