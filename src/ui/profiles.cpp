#include <std_include.hpp>

#include "profiles.hpp"
#include "settings.hpp"
#include "title_bar.hpp"

#include <components/profiles.hpp>
#include <components/steam_shortcuts.hpp>
#include <components/window.hpp>
#include <utils/imgui/draw.hpp>

namespace profiles_ui
{
	namespace
	{
		constexpr auto popup_padding = 28.0f;
		constexpr auto header_height = 64.0f;
		constexpr auto popup_id = "##profiles_popup";

		enum class edit_mode { none, create, rename, remove };

		bool open_requested = false;
		bool focus_name = false;
		profiles::index catalog;
		unsigned int selected = 0;
		edit_mode editing = edit_mode::none;
		std::array<char, 193> name{};
		std::string error;

		void refresh()
		{
			catalog = profiles::list();
			if (std::ranges::find(catalog.entries, selected, &profiles::entry::id) == catalog.entries.end())
			{
				selected = catalog.active;
			}
		}

		void start_edit(const edit_mode mode, const std::string& value = {})
		{
			editing = mode;
			error.clear();
			std::snprintf(name.data(), name.size(), "%s", value.c_str());
			focus_name = mode != edit_mode::remove;
		}

		void draw_header()
		{
			const auto origin = ImGui::GetWindowPos();
			const auto width = ImGui::GetWindowWidth();
			const auto mid_y = origin.y + header_height * 0.5f;
			draw::text_centered_y(fonts::font_type::bold, 24.0f, origin.x + popup_padding,
				mid_y, IM_COL32_WHITE, "PROFILES");
			draw::line({ origin.x + popup_padding, origin.y + header_height - 1.0f },
				{ origin.x + width - popup_padding, origin.y + header_height - 1.0f },
				IM_COL32(255, 255, 255, 25));

			draw::button close_button("##close_profiles", { 32.0f, 32.0f });
			const auto close = close_button.place({ origin.x + width - 52.0f, mid_y - 16.0f });
			if (close.hovered)
			{
				draw::rect_filled(close.min, close.max, IM_COL32(255, 255, 255, 30), 6.0f);
			}
			const auto x = close.min.x + 16.0f;
			draw::line({ x - 5.0f, mid_y - 5.0f }, { x + 5.0f, mid_y + 5.0f }, IM_COL32_WHITE);
			draw::line({ x - 5.0f, mid_y + 5.0f }, { x + 5.0f, mid_y - 5.0f }, IM_COL32_WHITE);
			if (close.clicked || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
			{
				ImGui::CloseCurrentPopup();
			}
		}

		void draw_list(const float height)
		{
			ImGui::BeginDisabled(editing != edit_mode::none);
			if (ImGui::BeginChild("##profile_list", { 0.0f, height }))
			{
				for (const auto& item : catalog.entries)
				{
					ImGui::PushID(static_cast<int>(item.id));
					const auto active = item.id == catalog.active;
					if (ImGui::Selectable("##profile", item.id == selected, ImGuiSelectableFlags_None, { 0.0f, 32.0f }))
					{
						selected = item.id;
						error.clear();
					}

					const auto min = ImGui::GetItemRectMin();
					const auto max = ImGui::GetItemRectMax();
					const auto label = active ? "Active: " + item.name : item.name;
					ImGui::PushClipRect(min, max, true);
					draw::text_centered_y(fonts::font_type::regular, 17.0f, min.x + 8.0f,
						(min.y + max.y) * 0.5f, IM_COL32_WHITE, label);
					ImGui::PopClipRect();
					if (draw::text_size(fonts::font_type::regular, 17.0f, label).x > max.x - min.x - 8.0f
						&& ImGui::BeginItemTooltip())
					{
						ImGui::TextUnformatted(label.c_str());
						ImGui::EndTooltip();
					}
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			ImGui::EndDisabled();
		}

		void draw_actions()
		{
			const auto item = std::ranges::find(catalog.entries, selected, &profiles::entry::id);
			const auto has_selection = item != catalog.entries.end();
			const auto inactive = has_selection && selected != catalog.active;
			if (editing == edit_mode::none)
			{
				ImGui::BeginDisabled(!inactive);
				const auto switch_clicked = ImGui::Button("Switch");
				ImGui::EndDisabled();
				if (switch_clicked)
				{
					profiles::switch_to(selected);
					refresh();
					error.clear();
					return;
				}
				ImGui::SameLine();
				if (ImGui::Button("New profile"))
				{
					start_edit(edit_mode::create);
				}
				ImGui::SameLine();
				ImGui::BeginDisabled(!has_selection);
				if (ImGui::Button("Rename"))
				{
					start_edit(edit_mode::rename, item->name);
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::BeginDisabled(!inactive || catalog.entries.size() <= 1);
				if (ImGui::Button("Delete..."))
				{
					start_edit(edit_mode::remove);
				}
				ImGui::EndDisabled();
				return;
			}

			const auto removing = editing == edit_mode::remove;
			bool submitted = false;
			if (removing)
			{
				ImGui::TextWrapped("Delete the selected profile?");
			}
			else
			{
				if (std::exchange(focus_name, false))
				{
					ImGui::SetKeyboardFocusHere();
				}
				ImGui::SetNextItemWidth(-1.0f);
				submitted = ImGui::InputTextWithHint("##profile_name", "Profile name", name.data(), name.size(),
					ImGuiInputTextFlags_EnterReturnsTrue);
			}
			if (ImGui::Button(removing ? "Confirm delete" : editing == edit_mode::create ? "Create copy" : "Save name")
				|| submitted)
			{
				switch (editing)
				{
				case edit_mode::create:
					selected = profiles::create(name.data());
					break;
				case edit_mode::rename:
					profiles::rename(selected, name.data());
					break;
				case edit_mode::remove:
					profiles::remove(selected);
					break;
				default:
					break;
				}
				editing = edit_mode::none;
				refresh();
				error.clear();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
			{
				editing = edit_mode::none;
				error.clear();
			}
		}
	}

	void open()
	{
		settings::close_settings();
		open_requested = true;
	}

	void draw()
	{
		if (std::exchange(open_requested, false))
		{
			catalog = {};
			selected = 0;
			editing = edit_mode::none;
			error.clear();
			try
			{
				refresh();
			}
			catch (const std::exception& e)
			{
				error = e.what();
			}
			ImGui::OpenPopup(popup_id);
		}
		if (!ImGui::IsPopupOpen(popup_id))
		{
			return;
		}

		const auto screen = ImGui::GetIO().DisplaySize;
		const auto top = title_bar::title_bar_height;
		ImGui::SetNextWindowPos({ screen.x * 0.5f, (screen.y + top) * 0.5f },
			ImGuiCond_Always, { 0.5f, 0.5f });
		ImGui::SetNextWindowSize({ std::min(580.0f, screen.x - 20.0f),
			std::min(420.0f, screen.y - top - 20.0f) });
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { popup_padding, 12.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 5.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 12.0f, 6.0f });
		ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(17, 24, 38, 255));
		ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 150));
		ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);
		constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
		if (ImGui::BeginPopupModal(popup_id, nullptr, flags))
		{
			draw_header();
			ImGui::SetCursorPos({ popup_padding, header_height + 12.0f });
			const auto busy = profiles::switching_blocked();
			const auto has_shortcut_status = !steam_shortcuts::status().empty();
			const auto show_restart = steam_shortcuts::can_restart_steam();
			const auto footer_height = (show_restart ? 4.0f : 3.0f) * ImGui::GetFrameHeightWithSpacing()
				+ (has_shortcut_status ? 2.0f : 1.0f) * ImGui::GetTextLineHeightWithSpacing();
			draw_list(std::max(32.0f, ImGui::GetContentRegionAvail().y - footer_height));

			ImGui::BeginDisabled(busy || catalog.entries.empty());
			try
			{
				draw_actions();
			}
			catch (const std::exception& e)
			{
				error = e.what();
				try
				{
					refresh();
				}
				catch (const std::exception&)
				{
					catalog = {};
				}
			}
			ImGui::EndDisabled();
			if (busy)
			{
				ImGui::TextWrapped("Wait for the current launch or update to finish.");
			}
			if (!error.empty())
			{
				ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(251, 191, 36, 255));
				ImGui::TextWrapped("%s", error.c_str());
				ImGui::PopStyleColor();
			}
			if (has_shortcut_status)
			{
				ImGui::TextWrapped("%s", steam_shortcuts::status().c_str());
			}
			if (show_restart && ImGui::Button("Restart Steam"))
			{
				steam_shortcuts::restart_steam(window::window_handle);
			}
			ImGui::EndPopup();
		}
		ImGui::PopStyleColor(3);
		ImGui::PopStyleVar(5);
	}
}
