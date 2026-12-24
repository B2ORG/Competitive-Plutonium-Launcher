#include <std_include.hpp>

#include "overlay.hpp"
#include "popup.hpp"
#include "reporter.hpp"
#include "settings.hpp"
#include "text_fit.hpp"
#include "title_bar.hpp"

#include <components/localization.hpp>
#include <components/reporter.hpp>
#include <components/updater.hpp>
#include <components/window.hpp>
#include <utils/dialog.hpp>
#include <utils/imgui/draw.hpp>

namespace reporter_ui
{
	namespace
	{
		using localization::entry;
		using popup::control_height;
		using popup::grey;
		using popup::amber;

		constexpr auto row_height = 56.0f;
		constexpr auto row_gap = 4.0f;
		constexpr auto row_inset = 14.0f;
		constexpr auto row_rounding = 6.0f;
		constexpr auto rows_padding = 12.0f;
		constexpr auto button_gap = 8.0f;
		constexpr auto message_height = 22.0f;
		constexpr auto screen_margin = 40.0f;

		// separator, question, game buttons, message
		constexpr auto footer_height = 14.0f + message_height + 6.0f + control_height + 10.0f + message_height + 12.0f;
		constexpr auto outcome_height = 190.0f;

		enum class stage { choose, running, finished };

		bool visible = false;
		bool focus_window = false;
		bool reset_scroll = false;
		stage current = stage::choose;
		reporter::install selected;

		// written by the report task, read once it is no longer running
		struct
		{
			std::optional<reporter::result> report;
			std::string error;
		} outcome;

		void refresh()
		{
			current = stage::choose;
			reset_scroll = true;
			selected = reporter::inspect();
		}

		const launcher::game* find_game(const std::string& id)
		{
			const auto games = launcher::get()->get_supported_games();
			const auto it = std::ranges::find(games, id, &launcher::game::id);
			return it == games.end() ? nullptr : *it;
		}

		void start(const std::string& game_id, const reporter::crash* problem)
		{
			// opens in the last folder picked since the launcher started
			static auto last_directory = reporter::downloads_directory();
			const auto directory = utils::dialog::pick_folder_path(window::window_handle,
				localization::get_wide(entry::reporter_ui_pick_folder).c_str(), last_directory);
			if (!directory)
			{
				return;
			}
			last_directory = *directory;

			outcome = {};
			overlay::options options;
			if (const auto* game = find_game(game_id))
			{
				options.accent = game->color;
			}

			const auto started = overlay::run_task(std::string{ localization::get(entry::reporter_task_title) },
				[install = selected, directory = *directory, game_id, crash = problem ? std::optional{ *problem } : std::nullopt]
				(const overlay::progress& progress)
			{
				try
				{
					outcome.report = reporter::create(install, game_id, crash ? &*crash : nullptr,
						directory, progress);
				}
				catch (const std::exception& e)
				{
					outcome.error = e.what();
				}
			}, options);

			if (started)
			{
				current = stage::running;
			}
		}

		std::string format_size(const uint64_t bytes)
		{
			constexpr auto kilobyte = 1024.0;
			const auto size = static_cast<double>(bytes);
			return size < kilobyte * kilobyte ? std::format("{:.0f} KB", std::ceil(size / kilobyte))
				: std::format("{:.1f} MB", size / (kilobyte * kilobyte));
		}

		void draw_text(const fonts::font_type font, const float size, const float x, const float center_y,
			const float max_width, const ImU32 color, const std::string& text)
		{
			const auto fitted = text_fit::draw_line_centered_y(font, size, x, center_y, max_width, color, text);
			text_fit::tooltip_if_truncated(fitted.truncated, { x, center_y - fitted.font_size * 0.5f },
				{ x + fitted.size.x, center_y + fitted.font_size * 0.5f }, text, max_width);
		}

		float button_width(const std::string_view label)
		{
			return std::clamp(draw::text_size(fonts::font_type::bold, 15.0f, label).x + 24.0f, 96.0f, 170.0f);
		}

		void draw_crash(const reporter::crash& item, const float x, const float y, const bool enabled)
		{
			const ImVec2 row_max{ x + popup::content_width, y + row_height };
			const auto mid_y = y + row_height * 0.5f;
			if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect({ x, y }, row_max))
			{
				draw::rect_filled({ x, y }, row_max, IM_COL32(255, 255, 255, 10), row_rounding);
			}

			const auto* game = find_game(item.game_id);
			auto title = game ? game->name : utils::string::to_upper(item.game_id);
			if (item.mode == "mp")
			{
				title = localization::format(entry::reporter_ui_multiplayer, title);
			}
			const auto& time = item.time;
			const auto details = std::format("{:04}-{:02}-{:02} {:02}:{:02}, {}, {}",
				time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, item.revision, format_size(item.size));

			const auto label = localization::get(entry::reporter_ui_create);
			const auto width = button_width(label);
			const auto button_x = row_max.x - (row_height - control_height) * 0.5f - width;
			const auto text_x = x + row_inset;
			draw_text(fonts::font_type::regular, 20.0f, text_x, mid_y - 10.0f, button_x - button_gap - text_x,
				game ? game->color : IM_COL32_WHITE, title);
			draw_text(fonts::font_type::regular, 14.0f, text_x, mid_y + 11.0f, button_x - button_gap - text_x,
				grey, details);

			if (popup::button("##create", { button_x, mid_y - control_height * 0.5f }, width, label,
				popup::primary, enabled))
			{
				start(item.game_id, &item);
			}
		}

		void draw_crashes(const ImVec2 pos, const float height, const float rows_height, const bool enabled)
		{
			if (selected.crashes.empty())
			{
				draw_text(fonts::font_type::regular, 16.0f, pos.x, pos.y + height * 0.5f, popup::content_width, grey,
					std::string{ localization::get(selected.root.empty() ? entry::reporter_ui_no_install
						: entry::reporter_ui_no_crashes) });
				return;
			}

			ImGui::SetCursorScreenPos(pos);
			ImGui::SetNextWindowContentSize({ 0.0f, rows_height });
			if (std::exchange(reset_scroll, false))
			{
				ImGui::SetNextWindowScroll({ -1.0f, 0.0f });
			}

			popup::push_scrollbar_style();
			const ImVec2 size{ popup::content_width + popup::scrollbar_size + popup::scrollbar_gap, height };
			if (ImGui::BeginChild("##crashes", size, false, ImGuiWindowFlags_NoBackground))
			{
				const auto origin = ImGui::GetCursorScreenPos();
				for (size_t i = 0; i < selected.crashes.size(); ++i)
				{
					ImGui::PushID(static_cast<int>(i));
					draw_crash(selected.crashes[i], origin.x,
						origin.y + rows_padding + (row_height + row_gap) * static_cast<float>(i), enabled);
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			popup::pop_scrollbar_style();
		}

		void draw_games(const float x, float y, const bool busy, const bool enabled)
		{
			draw::rect_filled({ x, y - 1.0f }, { x + popup::content_width, y }, popup::separator_color);
			y += 14.0f;

			draw_text(fonts::font_type::regular, 16.0f, x, y + message_height * 0.5f, popup::content_width,
				IM_COL32_WHITE, std::string{ localization::get(entry::reporter_ui_other) });
			y += message_height + 6.0f;

			const auto games = launcher::get()->get_supported_games();
			const auto count = static_cast<float>(games.size());
			const auto width = (popup::content_width - button_gap * (count - 1.0f)) / count;
			auto button_x = x;
			for (const auto* game : games)
			{
				if (popup::button(game->id.c_str(), { button_x, y }, width, utils::string::to_upper(game->name),
					popup::neutral, enabled))
				{
					start(game->id, nullptr);
				}
				if (enabled && !selected.games_with_logs.contains(game->id))
				{
					ImGui::SetItemTooltip("%s", localization::c_str(entry::reporter_ui_no_logs));
				}
				button_x += width + button_gap;
			}
			y += control_height + 10.0f;

			const auto empty = !busy && !selected.root.empty() && selected.empty();
			popup::message(x, y + message_height * 0.5f, popup::content_width, empty ? amber : grey,
				std::string{ localization::get(busy ? entry::profiles_ui_busy_notice
					: empty ? entry::reporter_ui_nothing : entry::reporter_ui_save_hint) });
		}

		bool draw_outcome(const ImVec2 min, const ImVec2 max)
		{
			const auto x = min.x + popup::padding;
			const auto buttons_y = max.y - popup::padding - control_height;
			auto y = min.y + popup::header_height + 26.0f;

			const auto back = localization::get(entry::onboarding_back);
			const auto back_width = button_width(back);
			const auto go_back = popup::button("##back",
				{ max.x - popup::padding - back_width, buttons_y }, back_width, back);

			if (!outcome.report)
			{
				text_fit::draw_wrapped(fonts::font_type::regular, 16.0f, { x, y - 8.0f }, popup::content_width,
					amber, outcome.error, 4);
				return go_back;
			}

			const auto& report = *outcome.report;
			draw_text(fonts::font_type::regular, 20.0f, x, y, popup::content_width, IM_COL32_WHITE,
				std::format("{} ({})", utils::io::path_to_utf8(report.file.filename()), format_size(report.size)));
			y += 24.0f;
			draw_text(fonts::font_type::regular, 14.0f, x, y, popup::content_width, grey,
				utils::io::path_to_utf8(report.file.parent_path()));
			y += 20.0f;
			text_fit::draw_wrapped(fonts::font_type::regular, 15.0f, { x, y }, popup::content_width, IM_COL32_WHITE,
				localization::get(entry::reporter_ui_send_hint), 2);
			if (report.unreadable_files)
			{
				popup::message(x, y + 52.0f, popup::content_width, amber,
					localization::format(entry::reporter_ui_unreadable, report.unreadable_files));
			}

			const auto show = localization::get(entry::reporter_ui_show_in_folder);
			const auto show_width = button_width(show);
			if (popup::button("##show", { x, buttons_y }, show_width, show, popup::primary))
			{
				// the full path, or an explorer.exe next to the launcher could run instead
				wchar_t windows[MAX_PATH]{};
				if (GetSystemWindowsDirectoryW(windows, MAX_PATH))
				{
					const auto explorer = std::filesystem::path(windows) / "explorer.exe";
					const auto arguments = std::format(L"/select,\"{}\"", report.file.native());
					ShellExecuteW(nullptr, L"open", explorer.c_str(), arguments.c_str(), nullptr, SW_SHOWNORMAL);
				}
			}
			const auto copy = localization::get(entry::reporter_ui_copy_path);
			if (popup::button("##copy", { x + show_width + button_gap, buttons_y }, button_width(copy), copy))
			{
				ImGui::SetClipboardText(utils::io::path_to_utf8(report.file).c_str());
			}
			return go_back;
		}

		void draw_popup()
		{
			const auto min = ImGui::GetWindowPos();
			const ImVec2 max{ min.x + ImGui::GetWindowWidth(), min.y + ImGui::GetWindowHeight() };
			draw::rect_filled(min, max, popup::overlay_color);

			const auto finished = current == stage::finished;
			const auto row_count = static_cast<float>(std::max<size_t>(selected.crashes.size(), 1));
			const auto rows_height = rows_padding * 2.0f + row_height * row_count + row_gap * (row_count - 1.0f);
			const auto unreadable = finished && outcome.report && outcome.report->unreadable_files;
			const auto content_height = finished ? popup::header_height + outcome_height + (unreadable ? message_height : 0.0f)
				: popup::header_height + rows_height + footer_height;
			const auto height = std::min(content_height, max.y - min.y - screen_margin * 2.0f);

			const ImVec2 popup_min{ std::floor((min.x + max.x - popup::width) * 0.5f),
				std::floor((min.y + max.y - height) * 0.5f) };
			const ImVec2 popup_max{ popup_min.x + popup::width, popup_min.y + height };
			popup::frame(popup_min, popup_max);

			auto go_back = false;
			auto title = entry::reporter_ui_title;
			auto subtitle = entry::reporter_ui_subtitle;
			if (finished)
			{
				title = outcome.report ? entry::reporter_ui_ready : entry::reporter_ui_failed;
				go_back = draw_outcome(popup_min, popup_max);
			}
			else
			{
				// an update replaces the files the report describes
				const auto busy = updater::pluto::updating();
				const auto enabled = !busy && !selected.empty();
				const auto x = popup_min.x + popup::padding;
				const auto rows_y = popup_min.y + popup::header_height;
				draw_crashes({ x, rows_y }, popup_max.y - footer_height - rows_y, rows_height, enabled);
				draw_games(x, popup_max.y - footer_height, busy, enabled);
			}

			const auto close_clicked = popup::header(popup_min, localization::get(title),
				finished ? std::string_view{} : localization::get(subtitle));
			if (close_clicked || (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive()))
			{
				close();
			}
			else if (go_back)
			{
				refresh();
			}
		}
	}

	void open()
	{
		settings::close_settings();
		visible = true;
		focus_window = true;
		refresh();
	}

	void close()
	{
		visible = false;
	}

	void draw()
	{
		if (!visible)
		{
			return;
		}

		// the title bar stays clickable, so the settings popup can replace this one
		if (settings::is_open())
		{
			close();
			return;
		}

		// the report shows its progress instead, the popup comes back afterwards
		if (overlay::busy())
		{
			return;
		}
		if (current == stage::running)
		{
			current = stage::finished;
		}

		const auto top = title_bar::title_bar_height;
		const auto& io = ImGui::GetIO();

		ImGui::SetNextWindowPos({ 0.0f, top });
		ImGui::SetNextWindowSize({ io.DisplaySize.x, io.DisplaySize.y - top });
		if (std::exchange(focus_window, false))
		{
			ImGui::SetNextWindowFocus();
		}

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0.0f, 0.0f });
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

		constexpr auto flags =
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings;

		if (ImGui::Begin("##reporter_popup", nullptr, flags))
		{
			draw_popup();
		}

		ImGui::End();
		ImGui::PopStyleVar(2);
	}
}
