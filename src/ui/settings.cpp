#include <std_include.hpp>

#include "settings.hpp"
#include "popup.hpp"
#include "reporter.hpp"
#include "text_fit.hpp"
#include "title_bar.hpp"
#include "overlay.hpp"

#include "components/window.hpp"
#include "components/migrator.hpp"
#include "components/steam_shortcuts.hpp"
#include "components/dxvk.hpp"
#include "components/updater.hpp"
#include "components/tools.hpp"
#include "components/localization.hpp"

#include <utils/dialog.hpp>
#include <utils/plutonium.hpp>
#include <utils/steam_shortcut_store.hpp>
#include <utils/imgui/draw.hpp>

namespace settings
{
	namespace
	{
		using popup::control_height;
		using popup::control_rounding;

		constexpr auto setting_height = 68.0f;
		constexpr auto setting_width = popup::content_width;
		constexpr auto control_width = 275.0f;
		constexpr auto toggle_width = 46.0f;
		constexpr auto label_control_gap = 16.0f;
		constexpr auto label_desc_gap = 4.0f;

		struct setting_layout
		{
			text_fit::wrapped_text name;
			text_fit::wrapped_text description;
			float row_height = setting_height;
			float indent = 0.0f;
		};

		bool reset_scroll = false;
		bool refresh_page = false;
		bool open = false;
		bool change_made = false;
		settings_page page;
		std::string page_subtitle;
		ImU32 page_title_color = IM_COL32_WHITE;

		void show_install_error(const std::string_view message)
		{
			MessageBoxW(window::window_handle, utils::string::from_utf8(message).c_str(),
				localization::get_wide(localization::entry::settings_install_folder_dialog_title).c_str(),
				MB_OK | MB_ICONWARNING);
		}

		void show_save_error()
		{
			const auto message = localization::format_wide(localization::entry::settings_save_error, config::save_error());
			MessageBoxW(window::window_handle, message.c_str(),
				localization::get_wide(localization::entry::settings_dialog_title).c_str(), MB_OK | MB_ICONWARNING);
		}

		enum class new_install { not_empty, declined, failed, ready };

		// An empty folder becomes a new install: the launcher downloads Plutonium into it.
		new_install prepare_empty_install_folder(const std::filesystem::path& folder)
		{
			std::error_code error;
			if (!folder.is_absolute() || !std::filesystem::is_directory(folder, error)
				|| !std::filesystem::is_empty(folder, error) || error
				|| utils::plutonium::same_install_path(folder, utils::plutonium::get_regular_install_path()))
			{
				return new_install::not_empty;
			}

			const auto question = localization::format_wide(
				localization::entry::settings_install_folder_confirm_empty, utils::io::path_to_utf8(folder));
			if (MessageBoxW(window::window_handle, question.c_str(),
				localization::get_wide(localization::entry::settings_install_folder_dialog_title).c_str(),
				MB_YESNO | MB_ICONQUESTION) != IDYES)
			{
				return new_install::declined;
			}

			const auto bin = folder / "bin";
			const auto storage = folder / "storage";
			const auto made_bin = std::filesystem::create_directory(bin, error);
			const auto made_storage = !error && std::filesystem::create_directory(storage, error);
			if (error || utils::plutonium::install_path_error(folder))
			{
				// Leave existing directories alone and remove only empty directories we just created.
				if (made_storage)
				{
					std::filesystem::remove(storage, error);
				}
				if (made_bin)
				{
					std::filesystem::remove(bin, error);
				}
				show_install_error(localization::get(localization::entry::settings_install_folder_create_failed));
				return new_install::failed;
			}
			return new_install::ready;
		}

		void open_install_folder()
		{
			try
			{
				const auto path = utils::plutonium::get_install_path();
				std::error_code error;
				if (path.is_absolute() && std::filesystem::is_directory(path, error)
					&& reinterpret_cast<INT_PTR>(ShellExecuteW(window::window_handle, L"open", path.c_str(),
						nullptr, nullptr, SW_SHOWNORMAL)) > 32)
				{
					return;
				}
			}
			catch (const std::filesystem::filesystem_error&)
			{
			}
			show_install_error(localization::get(localization::entry::settings_install_folder_open_failed));
		}

		bool can_change_install_folder()
		{
			auto busy = updater::pluto::updating() || overlay::busy();
#ifdef CPL_MANIFEST_TOOLS
			busy |= overlay::busy(overlay::task_slot::patches);
#endif
			if (busy)
			{
				show_install_error(localization::get(localization::entry::settings_install_folder_wait_task));
				return false;
			}
			return true;
		}

		void set_install_folder(std::string folder)
		{
			auto& current = config::info.plutonium_install_path;
			if (current == folder)
			{
				return;
			}

			std::swap(current, folder);
			if (!config::save())
			{
				std::swap(current, folder);
				show_save_error();
				return;
			}

			change_made = false;
			steam_shortcuts::sync();
			updater::pluto::start();
			tools::queue_reconcile();
		}

		void reset_install_folder();

		void browse_install_folder()
		{
			if (!can_change_install_folder())
			{
				return;
			}
			// starts in the selected folder, or its closest existing parent
			const auto folder = utils::dialog::pick_folder_path(window::window_handle,
				localization::get_wide(localization::entry::settings_install_folder_pick_title).c_str(),
				utils::plutonium::get_install_path());
			if (!folder)
			{
				return;
			}
			// picking the default folder means "Default", not a custom path that happens to match it
			if (utils::plutonium::same_install_path(*folder, utils::plutonium::get_launcher_data_path()))
			{
				reset_install_folder();
				return;
			}
			if (const auto* error = utils::plutonium::install_path_error(*folder))
			{
				const auto prepared = prepare_empty_install_folder(*folder);
				if (prepared == new_install::not_empty)
				{
					show_install_error(error);
				}
				if (prepared != new_install::ready)
				{
					return;
				}
			}
			set_install_folder(utils::io::path_to_utf8(*folder));
		}

		void reset_install_folder()
		{
			if (!config::info.plutonium_install_path.empty() && can_change_install_folder())
			{
				if (utils::plutonium::same_install_path(utils::plutonium::get_launcher_data_path(),
					utils::plutonium::get_regular_install_path()))
				{
					show_install_error(localization::get(localization::entry::settings_install_folder_default_is_regular));
					return;
				}
				set_install_folder({});
			}
		}

		std::string safe_draw_path(const std::string& text, const float size, const float max_width)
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
				while (!tail.empty() && (static_cast<unsigned char>(tail.front()) & 0xC0) == 0x80)
				{
					tail.remove_prefix(1);
				}
			}

			return std::format("...{}", tail);
		}

		void save_config()
		{
			if (!change_made)
			{
				return;
			}

			change_made = false;
			if (!config::save())
			{
				show_save_error();
				return;
			}
			steam_shortcuts::sync();
			dxvk::on_settings_saved();
		}

		void close()
		{
			save_config();
			open = false;
		}

		void show_page(settings_page next_page, std::string subtitle, const ImU32 title_color, const bool reset = true)
		{
			for (auto* entry : page.settings)
			{
				delete entry;
			}

			page = std::move(next_page);
			page_subtitle = std::move(subtitle);
			page_title_color = title_color;
			open = true;
			if (reset)
			{
				reset_scroll = true;
			}
		}

		settings_page get_settings_page()
		{
			using localization::entry;

			auto* username = new text_setting(
				std::string{ localization::get(entry::settings_username_name) },
				std::string{ localization::get(entry::settings_username_desc) },
				&config::info.username);

			std::vector<choice_setting::option> language_options;
			constexpr auto language_count = static_cast<size_t>(localization::language::count);
			language_options.reserve(language_count);
			for (size_t i = 0; i < language_count; ++i)
			{
				const auto lang = static_cast<localization::language>(i);
				language_options.push_back({
					std::string{ localization::language_display_name(lang) },
					std::string{ localization::language_code(lang) }
				});
			}

			auto* language = new choice_setting(
				std::string{ localization::get(entry::settings_language_name) },
				std::string{ localization::get(entry::settings_language_desc) },
				std::move(language_options), &config::info.language, []()
			{
				localization::set_language(config::info.language);
				refresh_page = true;
			});

			auto* cinematic = new toggle_setting(
				std::string{ localization::get(entry::settings_cinematic_name) },
				std::string{ localization::get(entry::settings_cinematic_desc) },
				&config::info.show_startup_cinematic);

			auto* auto_updates = new toggle_setting(
				std::string{ localization::get(entry::settings_auto_updates_name) },
				std::string{ localization::get(entry::settings_auto_updates_desc) },
				&config::info.auto_patch_updates);

			auto* close_on_launch = new toggle_setting(
				std::string{ localization::get(entry::settings_close_on_launch_name) },
				std::string{ localization::get(entry::settings_close_on_launch_desc) },
				&config::info.close_on_launch);

#ifdef CPL_MANIFEST_TOOLS
			auto* background_updates = new toggle_setting(
				std::string{ localization::get(entry::settings_background_updates_name) },
				std::string{ localization::get(entry::settings_background_updates_desc) },
				&config::info.background_updates);
			background_updates->hide_when_ = [] { return config::info.close_on_launch || !config::info.auto_patch_updates; };
#endif

			auto* debug_console = new toggle_setting(
				std::string{ localization::get(entry::settings_debug_console_name) },
				std::string{ localization::get(entry::settings_debug_console_desc) },
				&config::info.show_debug_console);

			auto* install_folder = new directory_setting(
				std::string{ localization::get(entry::settings_install_folder_name) }, {},
				&config::info.plutonium_install_path, browse_install_folder,
				std::string{ localization::get(entry::settings_install_folder_default) }, reset_install_folder);

			auto* open_folder = new button_setting(
				std::string{ localization::get(entry::settings_open_folder_name) }, {},
				std::string{ localization::get(entry::settings_open_folder_btn) }, open_install_folder);

			// TODO: remove this after a bit of time.
			auto* manual_migrate = new button_setting(
				std::string{ localization::get(entry::settings_copy_configs_name) },
				std::string{ localization::get(entry::settings_copy_configs_desc) },
				std::string{ localization::get(entry::settings_copy_configs_btn) }, []()
			{
				if (const auto* error = utils::plutonium::install_path_error())
				{
					show_install_error(error);
				}
				else
				{
					migrator::run();
				}
			});

			auto* problem_report = new button_setting(
				std::string{ localization::get(entry::settings_report_name) },
				std::string{ localization::get(entry::settings_report_desc) },
				std::string{ localization::get(entry::settings_report_btn) }, reporter_ui::open);

			return { "settings", std::string{ localization::get(entry::settings_title) },
				{ username, language, cinematic, auto_updates,
#ifdef CPL_MANIFEST_TOOLS
				new toggle_setting(std::string{ localization::get(entry::settings_quarantine_name) },
					std::string{ localization::get(entry::settings_quarantine_desc) }, &config::info.quarantine_unknown_scripts),
#endif
				close_on_launch,
#ifdef CPL_MANIFEST_TOOLS
				background_updates,
#endif
				install_folder, open_folder, manual_migrate, problem_report, debug_console } };
		}

		settings_page get_game_page(const launcher::game& game)
		{
			using localization::entry;
			auto& info = config::get_game_settings(game.id);

			auto* game_folder = new directory_setting(
				std::string{ localization::get(entry::settings_game_folder_name) },
				localization::format(entry::settings_game_folder_desc, game.vanilla_binary_name),
				&info.install_path);

			// the original reason why this project became a thing
			auto* compat_mode = new toggle_setting(
				std::string{ localization::get(entry::settings_compat_mode_name) },
				std::string{ localization::get(entry::settings_compat_mode_desc) },
				&info.compatibility_mode);

			auto* additional_args = new text_setting(
				std::string{ localization::get(entry::settings_additional_args_name) },
				{}, &info.additional_args);

			auto* steam_shortcut = new toggle_setting(
				std::string{ localization::get(entry::settings_steam_shortcut_name) },
				std::string{ localization::get(entry::settings_steam_shortcut_desc) },
				&info.steam_shortcut);

			const auto wine = utils::steam::under_wine();
			std::vector<choice_setting::option> dxvk_options{
				{ std::string{ localization::get(entry::settings_dxvk_none) }, {} }
			};
			for (const auto branch : dxvk::branches)
			{
				dxvk_options.push_back({ std::string{ branch }, std::string{ branch } });
			}

			auto* dxvk = new choice_setting(
				std::string{ localization::get(entry::settings_dxvk_name) },
				std::string{ localization::get(wine ? entry::settings_dxvk_desc_wine : entry::settings_dxvk_desc_windows) },
				std::move(dxvk_options), wine ? nullptr : &info.dxvk_branch);

			return { game.id, localization::format(entry::settings_game_title, utils::string::to_upper(game.name)),
				{ game_folder, compat_mode, additional_args, steam_shortcut, dxvk } };
		}

		setting_layout measure_setting(const setting& s)
		{
			setting_layout layout{};
			if (s.hide_when_)
			{
				if (s.hide_when_())
				{
					layout.row_height = 0.0f;
					return layout;
				}
				layout.indent = 26.0f;
			}
			const auto max_width = std::max(80.0f, setting_width - layout.indent - s.control_area_width() - label_control_gap);
			layout.name = text_fit::measure_wrapped(fonts::font_type::regular, 20.0f, s.name_, max_width, 2, 15.0f);
			if (!s.description_.empty())
			{
				layout.description = text_fit::measure_wrapped(
					fonts::font_type::regular, 15.0f, s.description_, max_width, 3, 12.0f);
			}

			const auto block_height = layout.name.height
				+ (layout.description.lines.empty() ? 0.0f : label_desc_gap + layout.description.height);
			layout.row_height = std::max(setting_height, std::ceil(block_height + 24.0f));
			return layout;
		}

		void draw_label(const setting& s, const setting_layout& layout, const float x, const float mid_y)
		{
			if (layout.description.lines.empty())
			{
				text_fit::draw_wrapped_centered_y(fonts::font_type::regular, layout.name, x, mid_y, IM_COL32_WHITE);
				text_fit::tooltip_if_truncated(layout.name.truncated,
					{ x, mid_y - layout.name.height * 0.5f },
					{ x + layout.name.width, mid_y + layout.name.height * 0.5f },
					s.name_);
				return;
			}

			const auto total_height = layout.name.height + label_desc_gap + layout.description.height;
			const auto top_y = mid_y - total_height * 0.5f;
			const auto desc_y = top_y + layout.name.height + label_desc_gap;

			text_fit::draw_wrapped(fonts::font_type::regular, layout.name, { x, top_y }, IM_COL32_WHITE);
			text_fit::draw_wrapped(fonts::font_type::regular, layout.description, { x, desc_y },
				IM_COL32(150, 150, 150, 255));

			text_fit::tooltip_if_truncated(layout.name.truncated,
				{ x, top_y }, { x + layout.name.width, top_y + layout.name.height }, s.name_);
			text_fit::tooltip_if_truncated(layout.description.truncated,
				{ x, desc_y }, { x + layout.description.width, desc_y + layout.description.height }, s.description_);
		}

		void draw_setting(setting& s, const setting_layout& layout, const float x, const float y)
		{
			const auto control_x = x + setting_width - control_width;
			const auto control_y = y + (layout.row_height - control_height) * 0.5f;

			const auto middle = y + layout.row_height * 0.5f;
			if (layout.indent > 0.0f)
			{
				draw::rect_filled({ x + 7, y }, { x + 9, middle + 1 }, popup::separator_color);
				draw::rect_filled({ x + 9, middle - 1 }, { x + 19, middle + 1 }, popup::separator_color);
			}
			draw_label(s, layout, x + layout.indent, middle);
			s.draw({ control_x, control_y });
		}

		void draw_settings(const ImVec2 pos, const ImVec2 size, const std::vector<setting_layout>& layouts,
			const float rows_height)
		{
			ImGui::SetCursorScreenPos(pos);
			ImGui::SetNextWindowContentSize({ 0.0f, rows_height });
			if (reset_scroll)
			{
				ImGui::SetNextWindowScroll({ -1.0f, 0.0f });
				reset_scroll = false;
			}

			constexpr auto flags = ImGuiWindowFlags_NoBackground;
			const ImVec2 child_size{ size.x + popup::scrollbar_size + popup::scrollbar_gap, size.y };
			popup::push_scrollbar_style();

			if (ImGui::BeginChild("##setting_entries", child_size, false, flags))
			{
				const auto origin = ImGui::GetCursorScreenPos();
				const auto settings_count = page.settings.size();

				ImGui::PushID(page.id.c_str());

				auto y = origin.y;
				for (size_t i = 0; i < settings_count; ++i)
				{
					const auto& layout = layouts[i];
					if (layout.row_height == 0.0f) continue;

					ImGui::PushID(static_cast<int>(i));
					draw_setting(*page.settings[i], layout, origin.x, y);
					ImGui::PopID();

					y += layout.row_height;

					// no separator after the last setting
					if (i + 1 < settings_count)
					{
						draw::rect_filled({ origin.x, y - 1.0f },
							{ origin.x + setting_width, y }, popup::separator_color);
					}
				}

				ImGui::PopID();
			}

			ImGui::EndChild();
			popup::pop_scrollbar_style();
		}

		void draw_popup()
		{
			const auto min = ImGui::GetWindowPos();
			const ImVec2 max{ min.x + ImGui::GetWindowWidth(), min.y + ImGui::GetWindowHeight() };

			draw::rect_filled(min, max, popup::overlay_color);

			const auto screen_margin = 40.0f;
			const auto& shortcut_status = steam_shortcuts::status();
			const auto game_settings = page.id != "settings";
			const auto show_shortcut_status = game_settings && !shortcut_status.empty();
			const auto can_restart = show_shortcut_status && steam_shortcuts::can_restart_steam();
			const auto footer_height = can_restart ? 48.0f : popup::padding;

			std::vector<setting_layout> layouts;
			layouts.reserve(page.settings.size());
			auto rows_height = 0.0f;
			for (const auto* entry : page.settings)
			{
				layouts.push_back(measure_setting(*entry));
				rows_height += layouts.back().row_height;
			}

			const auto content_height = popup::header_height + rows_height + footer_height;
			const auto popup_height = std::min(content_height, max.y - min.y - screen_margin * 2.0f);

			const ImVec2 popup_min = { std::floor((min.x + max.x - popup::width) * 0.5f),
				std::floor((min.y + max.y - popup_height) * 0.5f) };
			const ImVec2 popup_max{ popup_min.x + popup::width, popup_min.y + popup_height };

			// the actual settings
			const ImVec2 settings_min = { popup_min.x + popup::padding, popup_min.y + popup::header_height };
			const ImVec2 settings_size = { setting_width, popup_max.y - settings_min.y - footer_height };
			draw_settings(settings_min, settings_size, layouts, rows_height);

			if (std::exchange(refresh_page, false))
			{
				show_page(get_settings_page(), std::string{ localization::get(localization::entry::settings_subtitle) },
					IM_COL32_WHITE, false);
			}

			popup::frame(popup_min, popup_max);

			const auto footer_center = popup_max.y - footer_height * 0.5f;
			const auto restart_label = localization::get(localization::entry::settings_restart_steam);
			const auto restart_width = std::clamp(
				draw::text_size(fonts::font_type::bold, 15.0f, restart_label).x + 24.0f, 140.0f, 200.0f);
			if (show_shortcut_status)
			{
				const auto right = popup_max.x - popup::padding - (can_restart ? restart_width + 12.0f : 0.0f);
				popup::message(settings_min.x, footer_center, right - settings_min.x, popup::amber, shortcut_status);
			}
			if (can_restart && popup::button("##restart_steam",
				{ popup_max.x - popup::padding - restart_width, footer_center - control_height * 0.5f },
				restart_width, restart_label))
			{
				steam_shortcuts::restart_steam(window::window_handle);
			}

			// players are used to escaping to exit menus by now
			const auto escaped = ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive();
			const auto close_clicked = popup::header(popup_min, page.title, page_subtitle, page_title_color);

			if (close_clicked || escaped)
			{
				close();
			}
		}
	}

	float setting::control_area_width() const
	{
		return control_width;
	}

	void text_setting::draw(const ImVec2 pos)
	{
		std::array<char, 512> buffer{};
		std::snprintf(buffer.data(), buffer.size(), "%s", (*this->var_).c_str());

		popup::push_field_style();
		ImGui::SetCursorScreenPos(pos);
		ImGui::SetNextItemWidth(control_width);

		if (ImGui::InputText("##text", buffer.data(), buffer.size()))
		{
			std::string value = buffer.data();
			if (this->var_ == &config::info.username)
			{
				utils::string::trim(value);
			}
			if (this->var_ != &config::info.username || !value.empty())
			{
				*this->var_ = std::move(value);
				change_made = true;
			}
		}

		popup::pop_field_style();
	}

	float toggle_setting::control_area_width() const
	{
		return toggle_width;
	}

	void toggle_setting::draw(const ImVec2 pos)
	{
		const auto toggle_height = 24.0f;

		draw::button toggle_button("##toggle", { toggle_width, toggle_height });

		const auto item = toggle_button.place({
			pos.x + control_width - toggle_width,
			pos.y + (control_height - toggle_height) * 0.5f
		});

		if (item.clicked)
		{
			*this->var_ = !*this->var_;
#ifdef CPL_MANIFEST_TOOLS
			if (var_ == &config::info.quarantine_unknown_scripts) tools::queue_reconcile();
			if (var_ == &config::info.background_updates || var_ == &config::info.close_on_launch
				|| var_ == &config::info.auto_patch_updates)
			{
				tools::update_download_settings(var_ == &config::info.auto_patch_updates);
			}
#endif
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
		const auto browse_label = localization::get(localization::entry::settings_browse);
		const auto reset_label = localization::get(localization::entry::settings_reset);
		const auto browse_width = std::clamp(
			draw::text_size(fonts::font_type::bold, 15.0f, browse_label).x + 20.0f, 90.0f, 115.0f);
		const auto reset_width = std::clamp(
			draw::text_size(fonts::font_type::bold, 15.0f, reset_label).x + 20.0f, 64.0f, 95.0f);
		constexpr auto gap = 8.0f;

		const auto empty = (*this->var_).empty();
		const auto show_reset = this->reset_ && !empty;
		const auto field_width = control_width - browse_width - gap - (show_reset ? reset_width + gap : 0.0f);

		const ImVec2 field_max{ pos.x + field_width, pos.y + control_height };
		draw::rect_filled(pos, field_max, IM_COL32(255, 255, 255, 15), control_rounding);

		const auto field_text_width = std::max(1.0f, field_width - 20.0f);
		if (empty)
		{
			const auto empty_text = this->empty_label_.empty()
				? std::string{ localization::get(localization::entry::settings_not_set) }
				: this->empty_label_;
			text_fit::draw_line_centered_y(fonts::font_type::regular, 15.0f,
				pos.x + 10.0f, pos.y + control_height * 0.5f, field_text_width,
				IM_COL32(150, 150, 150, 255), empty_text);
		}
		else
		{
			const auto shown = safe_draw_path(*this->var_, 15.0f, field_text_width);
			draw::text_centered_y(fonts::font_type::regular, 15.0f,
				pos.x + 10.0f, pos.y + control_height * 0.5f, IM_COL32_WHITE, shown);
		}

		if (show_reset && popup::button("##reset", { field_max.x + gap, pos.y }, reset_width, reset_label))
		{
			this->reset_();
			return;
		}

		// browse button
		if (popup::button("##browse", { pos.x + control_width - browse_width, pos.y }, browse_width, browse_label))
		{
			if (this->browse_)
			{
				this->browse_();
				return;
			}
			const auto folder = utils::dialog::pick_folder(window::window_handle,
				localization::get_wide(localization::entry::settings_game_folder_pick_title).c_str(), *this->var_);
			if (folder)
			{
				*this->var_ = *folder;
				change_made = true;
			}
		}
	}

	float button_setting::control_area_width() const
	{
		return std::clamp(draw::text_size(fonts::font_type::bold, 15.0f, this->text_).x + 24.0f, 110.0f, 160.0f);
	}

	void button_setting::draw(const ImVec2 pos)
	{
		const auto button_width = this->control_area_width();

		if (popup::button("##button", { pos.x + control_width - button_width, pos.y }, button_width, this->text_)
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
		const auto preview = current != this->options_.end()
			? std::string_view{ current->label }
			: localization::get(localization::entry::settings_unavailable);

		popup::push_field_style();
		ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, control_rounding);
		ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);

		ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(255, 255, 255, 15));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(255, 255, 255, 30));
		ImGui::PushStyleColor(ImGuiCol_PopupBg, popup::background_color);
		ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(59, 130, 246, 200));
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(255, 255, 255, 30));
		ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(255, 255, 255, 45));

		ImGui::SetCursorScreenPos(pos);
		ImGui::SetNextItemWidth(control_width);

		ImGui::BeginDisabled(!enabled);
		if (ImGui::BeginCombo("##choice", preview.data()))
		{
			for (const auto& entry : this->options_)
			{
				const auto selected = enabled && *this->var_ == entry.value;
				if (ImGui::Selectable(entry.label.c_str(), selected) && !selected)
				{
					*this->var_ = entry.value;
					change_made = true;
					if (this->on_change_)
					{
						this->on_change_();
					}
				}

				if (selected)
				{
					ImGui::SetItemDefaultFocus();
				}
			}

			ImGui::EndCombo();
		}
		ImGui::EndDisabled();

		ImGui::PopStyleColor(6);
		ImGui::PopStyleVar(2);
		popup::pop_field_style();
	}

	void open_settings()
	{
		save_config();
		show_page(get_settings_page(), std::string{ localization::get(localization::entry::settings_subtitle) },
			IM_COL32_WHITE);
	}

	bool is_open()
	{
		return open;
	}

	void close_settings()
	{
		if (open)
		{
			close();
		}
	}

	void open_game_settings(const launcher::game& game)
	{
		save_config();
		// the title already names the game
		show_page(get_game_page(game), {}, game.color);
	}

	void draw()
	{
		// a launch, update or DXVK change shows its progress instead, the popup comes back afterwards
		if (!open || overlay::busy())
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
