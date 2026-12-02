#include <std_include.hpp>

#include "settings.hpp"
#include "title_bar.hpp"

#include "components/window.hpp"
#include "components/migrator.hpp"
#include "components/steam_shortcuts.hpp"
#include "components/dxvk.hpp"

#include <utils/dialog.hpp>
#include <utils/plutonium.hpp>
#include <utils/steam_shortcut_store.hpp>
#include <utils/imgui/draw.hpp>

namespace settings
{
	namespace
	{
		constexpr auto popup_width = 580.0f;
		constexpr auto popup_padding = 28.0f;
		constexpr auto popup_header_height = 64.0f;

		constexpr auto setting_height = 68.0f;
		constexpr auto setting_width = popup_width - popup_padding * 2.0f;

		constexpr auto control_width = 275.0f;
		constexpr auto control_height = 36.0f;
		constexpr auto control_rounding = 6.0f;

		constexpr auto scrollbar_size = 8.0f;
		constexpr auto scrollbar_gap = 6.0f;

		bool reset_scroll = false;
		bool open = false;
		bool change_made = false;
		int opened_frame = 0;
		settings_page page;

		bool draw_button(const char* id, const ImVec2 pos, const float width, const std::string& label)
		{
			draw::button action_button(id, { width, control_height });
			const auto item = action_button.place(pos);

			draw::rect_filled(item.min, item.max,
				item.hovered ? IM_COL32(255, 255, 255, 60) : IM_COL32(255, 255, 255, 35), control_rounding);

			const auto text = draw::text_size(fonts::font_type::bold, 15.0f, label);
			draw::text_centered_y(fonts::font_type::bold, 15.0f,
				std::floor((item.min.x + item.max.x - text.x) * 0.5f),
				(item.min.y + item.max.y) * 0.5f, IM_COL32_WHITE, label);

			return item.clicked;
		}

		void open_appdata_folder()
		{
			const auto path = utils::plutonium::get_appdata_path();
			ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		}

		std::string safe_draw_path(std::string& text, const float size, const float max_width)
		{
			if (draw::text_size(fonts::font_type::regular, size, text).x <= max_width)
			{
				return text;
			}

			// trim from the front instead of the back, we want people to know where its at right?
			auto tail = std::string_view{ text };
			while (!tail.empty()
				&& draw::text_size(fonts::font_type::regular, size, std::format("...{}", tail)).x > max_width)
			{
				tail.remove_prefix(1);
			}

			return std::format("...{}", tail);
		}

		void save_config()
		{
			if (!change_made)
			{
				return;
			}

			config::save();
			steam_shortcuts::sync();
			dxvk::on_settings_saved();
			change_made = false;
		}

		void close()
		{
			save_config();
			open = false;
		}

		settings_page get_settings_page()
		{
			auto* username = new text_setting("Username",
				"The name that you appear as in-game", &config::info.username);

			auto* cinematic = new toggle_setting("Startup Cinematic",
				"Play the Plutonium intro on start", &config::info.show_startup_cinematic);

			auto* auto_updates = new toggle_setting("Automatic Tool Updates",
				"Whether to update installed tools upon launch", &config::info.auto_patch_updates);

			auto* close_on_launch = new toggle_setting("Close on Launch",
				"Whether or not to close when the game opens", &config::info.close_on_launch);

			auto* debug_console = new toggle_setting("Debug Console",
				"Next time you start the launcher, it will open the debug console", &config::info.show_debug_console);

			auto* appdata = new button_setting("Plutonium Install Folder",
				"Where your Plutonium client's files live at", "OPEN", open_appdata_folder);

			// TODO: remove this after a bit of time.
			auto* manual_migrate = new button_setting("Copy Plutonium Configs",
				"If your configs were not copied over already, click this button", "COPY", []()
			{
				migrator::run();
			});

			return { "settings", "SETTINGS", { username, cinematic, auto_updates, close_on_launch,
				appdata, manual_migrate, debug_console } };
		}

		settings_page get_game_page(const launcher::game& game)
		{
			auto& info = config::get_game_settings(game.id);

			auto* game_folder = new directory_setting("Game folder",
				std::format("Where {} is located", game.vanilla_binary_name), &info.install_path);

			// the original reason why this project became a thing
			auto* compat_mode = new toggle_setting("Compatibility mode",
				"Applies AMD Driver timeout fixes", &info.compatibility_mode);

			auto* additional_args = new text_setting("Additional args",
				{}, &info.additional_args);

			auto* steam_shortcut = new toggle_setting("Steam shortcut",
				"Add this game to your Steam library", &info.steam_shortcut);

			const auto wine = utils::steam::under_wine();
			std::vector<choice_setting::option> dxvk_options{ { "None", {} } };
			for (const auto branch : dxvk::branches)
			{
				dxvk_options.push_back({ std::string{ branch }, std::string{ branch } });
			}

			auto* dxvk = new choice_setting("DXVK (Vulkan)",
				wine ? "Wine or Proton manages DXVK in its prefix" : "Use 1.x for GPUs without Vulkan 1.3",
				std::move(dxvk_options), wine ? nullptr : &info.dxvk_branch);

			return { game.id, "GAME SETTINGS", { game_folder, compat_mode, additional_args, steam_shortcut, dxvk } };
		}

		void draw_label(const setting& s, const float x, const float mid_y)
		{
			if (s.description_.empty())
			{
				draw::text_centered_y(fonts::font_type::regular, 20.0f,
					x, mid_y, IM_COL32_WHITE, s.name_);
				return;
			}

			draw::text_centered_y(fonts::font_type::regular, 20.0f,
				x, mid_y - 10.0f, IM_COL32_WHITE, s.name_);
			draw::text_centered_y(fonts::font_type::regular, 15.0f,
				x, mid_y + 12.0f, IM_COL32(150, 150, 150, 255), s.description_);
		}

		void draw_setting(setting& s, const float x, const float y)
		{
			const auto control_x = x + setting_width - control_width;
			const auto control_y = y + (setting_height - control_height) * 0.5f;

			draw_label(s, x, y + setting_height * 0.5f);
			s.draw({ control_x, control_y });
		}

		void draw_settings(const ImVec2 pos, const ImVec2 size)
		{
			ImGui::SetCursorScreenPos(pos);

			constexpr auto flags = ImGuiWindowFlags_NoBackground;
			const ImVec2 child_size{ size.x + scrollbar_size + scrollbar_gap, size.y };

			ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, scrollbar_size);
			ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, scrollbar_size * 0.5f);

			ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(255, 255, 255, 18));
			ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(255, 255, 255, 70));
			ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(255, 255, 255, 120));
			ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(255, 255, 255, 160));

			if (ImGui::BeginChild("##setting_entries", child_size, false, flags))
			{
				if (reset_scroll)
				{
					ImGui::SetScrollY(0.0f);
					reset_scroll = false;
				}

				const auto origin = ImGui::GetCursorScreenPos();
				const auto settings_count = page.settings.size();

				ImGui::PushID(page.id.c_str());

				for (size_t i = 0; i < settings_count; ++i)
				{
					const auto y = origin.y + setting_height * static_cast<float>(i);

					ImGui::PushID(static_cast<int>(i));
					draw_setting(*page.settings[i], origin.x, y);
					ImGui::PopID();

					// no separator after the last setting
					if (i + 1 < settings_count)
					{
						draw::rect_filled({ origin.x, y + setting_height - 1.0f },
							{ origin.x + setting_width, y + setting_height }, IM_COL32(255, 255, 255, 25));
					}
				}

				ImGui::PopID();
				ImGui::SetCursorScreenPos({ origin.x, origin.y + setting_height * static_cast<float>(settings_count) });
				ImGui::Dummy({ 1.0f, 1.0f });
			}

			ImGui::EndChild();

			ImGui::PopStyleColor(4);
			ImGui::PopStyleVar(2);
		}

		bool draw_header(const ImVec2 popup_min)
		{
			constexpr auto close_size = 32.0f;

			draw::text_centered_y(fonts::font_type::bold, 24.0f, popup_min.x + popup_padding,
				popup_min.y + popup_header_height * 0.5f, IM_COL32_WHITE, page.title);

			draw::rect_filled({ popup_min.x + popup_padding, popup_min.y + popup_header_height - 1.0f },
				{ popup_min.x + popup_width - popup_padding, popup_min.y + popup_header_height }, IM_COL32(255, 255, 255, 25));

			draw::button close_button("##close", { close_size, close_size });
			const auto close_data = close_button.place({
				popup_min.x + popup_width - 20.0f - close_size,
				popup_min.y + (popup_header_height - close_size) * 0.5f
			});

			if (close_data.hovered)
			{
				const auto hovered_color = IM_COL32(255, 255, 255, 30);
				draw::rect_filled(close_data.min, close_data.max, hovered_color, control_rounding);
			}

			// repurposed title bar X button
			const ImVec2 c{ (close_data.min.x + close_data.max.x) * 0.5f, (close_data.min.y + close_data.max.y) * 0.5f };
			draw::line({ c.x - 5, c.y - 5 }, { c.x + 5, c.y + 5 }, IM_COL32_WHITE);
			draw::line({ c.x - 5, c.y + 5 }, { c.x + 5, c.y - 5 }, IM_COL32_WHITE);

			return close_data.clicked;
		}

		void draw_popup()
		{
			const auto min = ImGui::GetWindowPos();
			const ImVec2 max{ min.x + ImGui::GetWindowWidth(), min.y + ImGui::GetWindowHeight() };

			// black overlay
			const auto overlay_color = IM_COL32(0, 0, 0, 150);
			draw::rect_filled(min, max, overlay_color);

			const auto screen_margin = 40.0f;
			const auto& shortcut_status = steam_shortcuts::status();
			const auto show_shortcut_status = page.id != "settings" && !shortcut_status.empty();
			const auto can_restart = show_shortcut_status && steam_shortcuts::can_restart_steam();
			const auto footer_height = can_restart ? 48.0f : popup_padding;
			const auto content_height = popup_header_height + setting_height * static_cast<float>(page.settings.size()) + footer_height;
			const auto popup_height = std::min(content_height, max.y - min.y - screen_margin * 2.0f);

			const ImVec2 popup_min = { std::floor((min.x + max.x - popup_width) * 0.5f),
				std::floor((min.y + max.y - popup_height) * 0.5f) };
			const ImVec2 popup_max{ popup_min.x + popup_width, popup_min.y + popup_height };

			// the actual settings
			const ImVec2 settings_min = { popup_min.x + popup_padding, popup_min.y + popup_header_height };
			const ImVec2 settings_size = { setting_width, popup_max.y - settings_min.y - footer_height };
			draw_settings(settings_min, settings_size);

			// background
			const auto color = IM_COL32(17, 24, 38, 255);
			draw::rect_filled(popup_min, popup_max, color, 5.0f);
			draw::rect(popup_min, popup_max, title_bar::border_color, 1.0f, 5.0f);

			const auto footer_center = popup_max.y - footer_height * 0.5f;
			if (show_shortcut_status)
			{
				draw::text_centered_y(fonts::font_type::regular, 13.0f, settings_min.x,
					footer_center, IM_COL32(251, 191, 36, 255), shortcut_status);
			}
			constexpr auto restart_width = 140.0f;
			if (can_restart && draw_button("##restart_steam",
				{ popup_max.x - popup_padding - restart_width, footer_center - control_height * 0.5f },
				restart_width, "Restart Steam"))
			{
				steam_shortcuts::restart_steam(window::window_handle);
			}

			// players are used to escaping to exit menus by now
			const auto escaped = ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive();
			const auto close_clicked = draw_header(popup_min);

			if (close_clicked || escaped)
			{
				close();
			}
		}
	}

	void text_setting::draw(const ImVec2 pos)
	{
		std::array<char, 512> buffer{};
		std::snprintf(buffer.data(), buffer.size(), "%s", (*this->var_).c_str());

		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, control_rounding);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 12.0f, 9.0f });

		const auto field_color = IM_COL32(255, 255, 255, 15);
		const auto field_hover_color = IM_COL32(255, 255, 255, 30);

		ImGui::PushStyleColor(ImGuiCol_FrameBg, field_color);
		ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, field_hover_color);
		ImGui::PushStyleColor(ImGuiCol_FrameBgActive, field_hover_color);
		ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);

		ImGui::SetCursorScreenPos(pos);
		ImGui::SetNextItemWidth(control_width);

		if (ImGui::InputText("##text", buffer.data(), buffer.size()))
		{
			*this->var_ = buffer.data();
			change_made = true;
		}

		ImGui::PopStyleColor(4);
		ImGui::PopStyleVar(3);
	}

	void toggle_setting::draw(const ImVec2 pos)
	{
		const auto toggle_width = 46.0f;
		const auto toggle_height = 24.0f;

		draw::button toggle_button("##toggle", { toggle_width, toggle_height });

		const auto item = toggle_button.place({
			pos.x + control_width - toggle_width,
			pos.y + (control_height - toggle_height) * 0.5f
		});

		if (item.clicked)
		{
			*this->var_ = !*this->var_;
			change_made = true;
		}

		const auto inset = 3.0f;
		const auto knob = toggle_height - inset * 2.0f;

		const auto background = *this->var_
			? IM_COL32(59, 130, 246, 255)
			: IM_COL32(55, 65, 81, 255);

		draw::rect_filled(item.min, item.max, background, toggle_height * 0.5f);

		const auto knob_x = *this->var_
			? item.max.x - inset - knob
			: item.min.x + inset;

		draw::rect_filled(
			{ knob_x, item.min.y + inset },
			{ knob_x + knob, item.min.y + inset + knob },
			IM_COL32_WHITE,
			knob * 0.5f);
	}

	void directory_setting::draw(const ImVec2 pos)
	{
		// browse button
		constexpr auto browse_width = 90.0f;
		constexpr auto gap = 8.0f;
		constexpr auto field_width = control_width - browse_width - gap;

		const ImVec2 field_max{ pos.x + field_width, pos.y + control_height };
		const auto field_color = IM_COL32(255, 255, 255, 15);
		draw::rect_filled(pos, field_max, field_color, control_rounding);

		const auto empty = (*this->var_).empty();
		const auto shown = empty ? std::string{ "Not set" } : safe_draw_path(*this->var_, 15.0f, field_width - 20.0f);

		draw::text_centered_y(fonts::font_type::regular, 15.0f,
			pos.x + 10.0f, pos.y + control_height * 0.5f,
			empty ? IM_COL32(150, 150, 150, 255) : IM_COL32_WHITE, shown);

		// browse button
		if (draw_button("##browse", { field_max.x + gap, pos.y }, browse_width, "BROWSE"))
		{
			const auto folder = utils::dialog::pick_folder(window::window_handle, L"Select game folder", *this->var_);
			if (folder)
			{
				*this->var_ = *folder;
				change_made = true;
			}
		}
	}

	void button_setting::draw(const ImVec2 pos)
	{
		constexpr auto button_width = 110.0f;

		if (draw_button("##button", { pos.x + control_width - button_width, pos.y }, button_width, this->text_)
			&& this->on_click_)
		{
			this->on_click_();
		}
	}

	void choice_setting::draw(const ImVec2 pos)
	{
		const auto enabled = this->var_ != nullptr;
		const auto current = enabled
			? std::ranges::find(this->options_, *this->var_, &option::value)
			: this->options_.end();
		const auto preview = current != this->options_.end() ? current->label : std::string{ "Unavailable" };

		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, control_rounding);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 12.0f, 9.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, control_rounding);
		ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);

		const auto field_color = IM_COL32(255, 255, 255, 15);
		const auto field_hover_color = IM_COL32(255, 255, 255, 30);

		ImGui::PushStyleColor(ImGuiCol_FrameBg, field_color);
		ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, field_hover_color);
		ImGui::PushStyleColor(ImGuiCol_FrameBgActive, field_hover_color);
		ImGui::PushStyleColor(ImGuiCol_Button, field_color);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, field_hover_color);
		ImGui::PushStyleColor(ImGuiCol_Border, title_bar::border_color);
		ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(17, 24, 38, 255));
		ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(59, 130, 246, 200));
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(255, 255, 255, 30));
		ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(255, 255, 255, 45));

		ImGui::SetCursorScreenPos(pos);
		ImGui::SetNextItemWidth(control_width);

		ImGui::BeginDisabled(!enabled);
		if (ImGui::BeginCombo("##choice", preview.c_str()))
		{
			for (const auto& entry : this->options_)
			{
				const auto selected = enabled && *this->var_ == entry.value;
				if (ImGui::Selectable(entry.label.c_str(), selected) && !selected)
				{
					*this->var_ = entry.value;
					change_made = true;
				}

				if (selected)
				{
					ImGui::SetItemDefaultFocus();
				}
			}

			ImGui::EndCombo();
		}
		ImGui::EndDisabled();

		ImGui::PopStyleColor(10);
		ImGui::PopStyleVar(5);
	}

	void open_settings()
	{
		save_config();
		page = get_settings_page();
		open = true;
		reset_scroll = true;
		opened_frame = ImGui::GetFrameCount();
	}

	void open_game_settings(const launcher::game& game)
	{
		save_config();
		page = get_game_page(game);
		open = true;
		reset_scroll = true;
		opened_frame = ImGui::GetFrameCount();
	}

	void draw()
	{
		if (!open)
		{
			return;
		}

		const auto top = title_bar::title_bar_height;
		const auto& io = ImGui::GetIO();

		ImGui::SetNextWindowPos({ 0.0f, top });
		ImGui::SetNextWindowSize({ io.DisplaySize.x, io.DisplaySize.y - top });

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0.0f, 0.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

		constexpr auto flags =
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings;

		if (ImGui::Begin("##settings_popup", nullptr, flags))
		{
			draw_popup();
		}

		ImGui::End();
		ImGui::PopStyleVar(2);

		if (!ImGui::IsAnyItemActive())
		{
			save_config();
		}
	}
}
