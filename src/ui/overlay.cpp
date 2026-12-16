#include <std_include.hpp>

#include "overlay.hpp"
#include "title_bar.hpp"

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

		struct shared_state
		{
			std::mutex mutex;
			std::string status;
			float fraction = -1.0f;

			std::atomic<bool> busy{ false };
			std::atomic<bool> cancel{ false };
			std::thread worker;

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
			return slot == task_slot::foreground ? *foreground : *background;
		}

		std::string fit_end(const std::string& text, const float size, const float max_width)
		{
			if (draw::text_size(fonts::font_type::regular, size, text).x <= max_width)
			{
				return text;
			}

			auto head = std::string_view{ text };
			while (!head.empty()
				&& draw::text_size(fonts::font_type::regular, size, std::format("{}...", head)).x > max_width)
			{
				// drop one whole code point: its continuation bytes, then its lead byte
				while (!head.empty() && (static_cast<unsigned char>(head.back()) & 0xC0) == 0x80)
				{
					head.remove_suffix(1);
				}
				if (!head.empty())
				{
					head.remove_suffix(1);
				}
			}

			return std::format("{}...", head);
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

			draw::text(fonts::font_type::regular, 16.0f, pos, status_color,
				fit_end(status, 16.0f, width - percent_width - 16.0f));

			if (!percent.empty())
			{
				draw::text(fonts::font_type::regular, 16.0f,
					{ pos.x + width - percent_width, pos.y }, IM_COL32_WHITE, percent);
			}

			draw_bar(s.accent, { pos.x, bar_y }, { pos.x + width, bar_y + bar_height }, fraction);
		}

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

			draw::text(fonts::font_type::bold, 24.0f, { x, popup_min.y + popup_padding }, IM_COL32_WHITE, s.title);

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

		if (listener)
		{
			listener(status, fraction);
		}

		return !s.cancel;
	}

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
			draw_popup(s);
		}

		ImGui::End();
		ImGui::PopStyleVar(2);
	}

	void shutdown()
	{
		auto& foreground = state(task_slot::foreground);
		auto& background = state(task_slot::background);
		foreground.cancel = true;
		background.cancel = true;

		for (auto* task : { &foreground, &background })
		{
			if (task->worker.joinable())
			{
				task->worker.join();
			}
		}
	}
}
