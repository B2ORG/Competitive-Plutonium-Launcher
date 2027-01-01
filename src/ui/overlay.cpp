#include <std_include.hpp>

#include "overlay.hpp"
#include "text_fit.hpp"
#include "title_bar.hpp"

#ifdef CPL_MANIFEST_TOOLS
#include "popup.hpp"
#include <components/localization.hpp>
#include <future>
#include <optional>
#endif

#include <utils/imgui/draw.hpp>

namespace overlay
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		constexpr auto popup_width = 520.0f;
		constexpr auto popup_height = 170.0f;
		constexpr auto popup_padding = 28.0f;
		constexpr auto popup_rounding = 10.0f;
		constexpr auto bar_height = 8.0f;

		constexpr auto dim_color = IM_COL32(0, 0, 0, 170);
		constexpr auto popup_color = IM_COL32(17, 24, 38, 255);
		constexpr auto track_color = IM_COL32(255, 255, 255, 25);
		constexpr auto status_color = IM_COL32(150, 150, 150, 255);

#ifdef CPL_MANIFEST_TOOLS
		struct confirmation
		{
			std::string target;
			std::vector<tool_removal> removals;
			std::packaged_task<bool(bool)> finish;
			bool quarantine = false;
		};
#endif

		struct shared_state
		{
			std::mutex mutex;
			std::string status;
			float fraction = -1.0f;

			std::atomic<bool> busy{ false };
			std::atomic<bool> cancel{ false };
			std::thread worker;
#ifdef CPL_MANIFEST_TOOLS
			std::unique_ptr<confirmation> review;
#endif

			std::string title;
			ImU32 accent{};
			float show_after{};
			clock::time_point started{};
		};

		std::function<void(const std::string&, float)> listener;

		shared_state& state(task_slot slot)
		{
			static auto* foreground = new shared_state;
			static auto* background = new shared_state;
#ifdef CPL_MANIFEST_TOOLS
			static auto* patches = new shared_state;
			static auto* launcher_check = new shared_state;
			if (slot == task_slot::patches) return *patches;
			if (slot == task_slot::launcher_check) return *launcher_check;
#endif
			return slot == task_slot::foreground ? *foreground : *background;
		}

		void draw_bar(const ImU32 accent, const ImVec2 min, const ImVec2 max, const float fraction)
		{
			const auto width = max.x - min.x;
			const auto rounding = bar_height * 0.5f;

			draw::rect_filled(min, max, track_color, rounding);

			if (fraction >= 0.0f)
			{
				const auto fill = std::round(width * std::clamp(fraction, 0.0f, 1.0f));
				if (fill > 0.0f)
				{
					draw::rect_filled(min, { min.x + fill, max.y }, accent, rounding);
				}

				return;
			}

			constexpr auto segment = 0.3f;
			const auto t = static_cast<float>(std::fmod(ImGui::GetTime() * 0.8, 1.0));
			const auto start = std::lerp(-segment, 1.0f, t);

			const auto from = std::clamp(start, 0.0f, 1.0f);
			const auto to = std::clamp(start + segment, 0.0f, 1.0f);

			if (to > from)
			{
				draw::rect_filled({ min.x + width * from, min.y }, { min.x + width * to, max.y }, accent, rounding);
			}
		}

		void draw_progress(shared_state& s, const ImVec2 pos, const float width, const float bar_y)
		{
			std::string status;
			float fraction;
			{
				std::lock_guard lock(s.mutex);
				status = s.status;
				fraction = s.fraction;
			}

			const auto percent = fraction >= 0.0f
				? std::format("{}%", static_cast<int>(std::clamp(fraction, 0.0f, 1.0f) * 100.0f))
				: std::string{};
			const auto percent_width = draw::text_size(fonts::font_type::regular, 16.0f, percent).x;

			text_fit::draw_line(fonts::font_type::regular, 16.0f, pos,
				std::max(0.0f, width - percent_width - 16.0f), status_color, status, 12.0f);

			if (!percent.empty())
			{
				draw::text(fonts::font_type::regular, 16.0f,
					{ pos.x + width - percent_width, pos.y }, IM_COL32_WHITE, percent);
			}

			draw_bar(s.accent, { pos.x, bar_y }, { pos.x + width, bar_y + bar_height }, fraction);
		}

#ifdef CPL_MANIFEST_TOOLS
		std::optional<bool> draw_review(const confirmation& request)
		{
			if (!request.quarantine && request.removals.empty()) return true;
			using localization::entry;
			constexpr auto id = "##confirmation";
			constexpr float line = 34.0f;
			const auto warning = request.quarantine ? text_fit::measure_wrapped(fonts::font_type::regular, 17,
				localization::get(entry::patches_quarantine_confirm), popup::content_width) : text_fit::wrapped_text{};
			const auto list_height = request.quarantine ? warning.height : line * static_cast<float>(std::min<size_t>(5, request.removals.size()));
			const auto height = popup::header_height + list_height + 96;
			const auto screen = ImGui::GetIO().DisplaySize;
			if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
			ImGui::SetNextWindowSize({ popup::width, height });
			ImGui::SetNextWindowPos({ screen.x / 2, screen.y / 2 }, ImGuiCond_Always, { 0.5f, 0.5f });
			ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, popup::overlay_color);
			const bool open = ImGui::BeginPopupModal(id, nullptr,
				ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
			ImGui::PopStyleColor();
			if (!open) return {};

			const auto origin = ImGui::GetWindowPos();
			const auto left = origin.x + popup::padding;
			const auto right = left + popup::content_width;
			const auto top = origin.y + popup::header_height + 8;
			popup::frame(origin, { origin.x + popup::width, origin.y + height });
			const auto close = request.quarantine
				? popup::header(origin, localization::get(entry::settings_quarantine_name), {}, popup::amber)
				: popup::header(origin, localization::format(entry::patches_replace_install, request.target),
					localization::get(entry::patches_replace_title), popup::amber);

			if (request.quarantine)
			{
				text_fit::draw_wrapped(fonts::font_type::regular, warning, { left, top }, IM_COL32_WHITE);
			}
			else
			{
				ImGui::SetCursorScreenPos({ left, top });
				popup::push_scrollbar_style();
				ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0, 0 });
				if (ImGui::BeginChild("##removals", { popup::content_width, list_height }))
				{
					const auto games = launcher::get()->get_supported_games();
					for (const auto& item : request.removals)
					{
						const auto game = std::ranges::find(games, item.game, &launcher::game::id);
						const auto y = ImGui::GetCursorScreenPos().y + line / 2;
						const auto name = text_fit::draw_line_centered_y(fonts::font_type::bold, 16, left, y,
							popup::content_width - 152, IM_COL32_WHITE, item.name);
						text_fit::tooltip_if_truncated(name.truncated, { left, y - 14 }, { right - 152, y + 14 }, item.name);
						popup::message(right - 138, y, 120, popup::grey, game == games.end() ? item.game : (*game)->name);
						ImGui::Dummy({ 0, line });
					}
				}
				ImGui::EndChild();
				ImGui::PopStyleVar();
				popup::pop_scrollbar_style();
			}

			const auto y = top + list_height + 24;
			draw::line({ left, y - 16 }, { right, y - 16 }, popup::separator_color);
			const auto cancel = popup::button("##cancel", { right - 316, y }, 148, localization::get(entry::profiles_ui_cancel));
			const auto proceed = popup::button("##continue", { right - 160, y }, 160,
				localization::get(request.quarantine ? entry::patches_confirm_play : entry::patches_replace_continue), popup::danger);
			const bool dismiss = close || cancel || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
			if (dismiss || proceed) ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			if (dismiss) return false;
			if (proceed) return true;
			return {};
		}

		bool review_pending(shared_state& s)
		{
			std::unique_ptr<confirmation> request;
			std::optional<bool> answer;
			{
				std::lock_guard lock(s.mutex);
				if (!s.review) return false;
				answer = draw_review(*s.review);
				if (!answer) return true;
				request = std::move(s.review);
			}
			// A profile save may touch disk. Don't hold the progress mutex while it runs.
			request->finish(*answer);
			return request->quarantine || !request->removals.empty();
		}
#endif

		void draw_popup(shared_state& s)
		{
			const auto min = ImGui::GetWindowPos();
			const ImVec2 max{ min.x + ImGui::GetWindowWidth(), min.y + ImGui::GetWindowHeight() };

			// dim everything behind the popup
			draw::rect_filled(min, max, dim_color);

			const ImVec2 popup_min{
				std::floor((min.x + max.x - popup_width) * 0.5f),
				std::floor((min.y + max.y - popup_height) * 0.5f)
			};
			const ImVec2 popup_max{ popup_min.x + popup_width, popup_min.y + popup_height };

			draw::rect_filled(popup_min, popup_max, popup_color, popup_rounding);
			draw::rect(popup_min, popup_max, title_bar::border_color, 1.0f, popup_rounding);

			const auto x = popup_min.x + popup_padding;
			const auto inner_width = popup_width - popup_padding * 2.0f;

			text_fit::draw_line(fonts::font_type::bold, 24.0f, { x, popup_min.y + popup_padding },
				inner_width, IM_COL32_WHITE, s.title);

			const auto status_y = popup_min.y + popup_padding + 24.0f + 10.0f;
			draw_progress(s, { x, status_y }, inner_width, popup_max.y - popup_padding - bar_height);
		}
	}

	bool progress::operator()(const std::string& status, const float fraction) const
	{
		auto& s = state(slot_);
		std::lock_guard lock(s.mutex);
		s.status = status;
		s.fraction = fraction;

#ifdef CPL_MANIFEST_TOOLS
		// Headless console output belongs to the foreground startup sequence.
		if (slot_ != task_slot::foreground) return !s.cancel;
#endif
		if (listener)
		{
			listener(status, fraction);
		}

		return !s.cancel;
	}

#ifdef CPL_MANIFEST_TOOLS
	static bool ask(task_slot slot, std::string target, std::vector<tool_removal> removals,
		std::function<void()> save, bool quarantine)
	{
		if (slot != task_slot::foreground) return false;
		auto& s = state(slot);
		std::packaged_task<bool(bool)> finish([save = std::move(save)](bool approved)
		{
			if (approved && save) save();
			return approved;
		});
		auto result = finish.get_future();
		{
			std::lock_guard lock(s.mutex);
			if (s.cancel) return false;
			s.review = std::make_unique<confirmation>(std::move(target), std::move(removals), std::move(finish), quarantine);
		}
		return result.get();
	}

	bool progress::review_install(std::string target, std::vector<tool_removal> removals, std::function<void()> save) const
	{
		return ask(slot_, std::move(target), std::move(removals), std::move(save), false);
	}

	bool progress::confirm_quarantine() const
	{
		return ask(slot_, {}, {}, {}, true);
	}
#endif

	void set_listener(std::function<void(const std::string&, float)> callback)
	{
		listener = std::move(callback);
	}

	bool progress::cancelled() const
	{
		return state(slot_).cancel;
	}

	bool progress::wait(const float seconds) const
	{
		const auto end = clock::now() + std::chrono::duration_cast<clock::duration>(std::chrono::duration<float>(seconds));

		while (clock::now() < end)
		{
			if (cancelled())
			{
				return false;
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}

		return !cancelled();
	}

	bool run_task(std::string title, std::function<void(const progress&)> work, const options& opts)
	{
		auto& s = state(opts.slot);

		if (s.busy)
		{
			return false;
		}

		if (s.worker.joinable())
		{
			s.worker.join();
		}

		s.status = opts.slot == task_slot::background ? title : std::string{};
		s.title = std::move(title);
		s.accent = opts.accent;
		s.show_after = opts.show_after;
		s.started = clock::now();
		s.fraction = -1.0f;
		s.cancel = false;
		s.busy = true;

		try
		{
			s.worker = std::thread([&s, slot = opts.slot, work = std::move(work)]
			{
				try
				{
					work(progress{ slot });
				}
				catch (const std::exception& e)
				{
					printf("Task \"%s\" failed: %s\n", s.title.c_str(), e.what());
				}
				catch (...)
				{
					printf("Task \"%s\" failed.\n", s.title.c_str());
				}

				s.busy = false;
			});
		}
		catch (...)
		{
			s.busy = false;
			throw;
		}

		return true;
	}

	bool busy(task_slot slot)
	{
		return state(slot).busy;
	}

#ifdef CPL_MANIFEST_TOOLS
	void cancel(task_slot slot)
	{
		auto& s = state(slot);
		s.cancel = true;
		if (slot != task_slot::foreground) return;
		std::lock_guard lock(s.mutex);
		if (s.review)
		{
			s.review->finish(false);
			s.review.reset();
		}
	}
#endif

	void draw_background(const ImVec2 position, const float width)
	{
		auto& s = state(task_slot::background);
		if (s.busy && width > 0.0f)
		{
			draw_progress(s, position, width, position.y + 23.0f);
		}
	}

	void draw()
	{
		auto& s = state(task_slot::foreground);

		if (!s.busy)
		{
			return;
		}

		const auto elapsed = std::chrono::duration<float>(clock::now() - s.started).count();
		if (elapsed < s.show_after)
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

		if (ImGui::Begin("##overlay", nullptr, flags))
		{
#ifdef CPL_MANIFEST_TOOLS
			if (!review_pending(s))
#endif
			{
				draw_popup(s);
			}
		}

		ImGui::End();
		ImGui::PopStyleVar(2);
	}

	void shutdown()
	{
#ifdef CPL_MANIFEST_TOOLS
		// Release a worker awaiting a decision before joining it.
		cancel(task_slot::foreground);
#endif
		const auto tasks = { &state(task_slot::foreground), &state(task_slot::background),
#ifdef CPL_MANIFEST_TOOLS
			&state(task_slot::patches), &state(task_slot::launcher_check),
#endif
		};
		for (auto* task : tasks)
		{
			task->cancel = true;
		}
		for (auto* task : tasks)
		{
			if (task->worker.joinable())
			{
				task->worker.join();
			}
		}
	}
}
