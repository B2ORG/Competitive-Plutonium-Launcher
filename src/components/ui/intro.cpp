#include <std_include.hpp>

#include "intro.hpp"
#include "title_bar.hpp"
#include "resource.hpp"

#include "utils/imgui/draw.hpp"
#include "utils/imgui/video.hpp"

namespace intro
{
	namespace
	{
		enum class state
		{
			idle,
			playing,
			closing,
			done
		};

		video::player player{};
		state current = state::idle;
	}

	void start()
	{
		current = player.open(IDR_INTRO) ? state::playing : state::done;
	}

	void draw()
	{
		if (current == state::idle || current == state::done)
		{
			return;
		}

		if (current == state::closing)
		{
			player.close();
			current = state::done;
			return;
		}

		const auto& io = ImGui::GetIO();
		const bool finished = player.finished();
		const auto& frame = player.update();

		const ImVec2 pos{ 0.0f, title_bar::title_bar_height };
		const ImVec2 size{ io.DisplaySize.x, io.DisplaySize.y - title_bar::title_bar_height };

		ImGui::SetNextWindowPos(pos);
		ImGui::SetNextWindowSize(size);

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

		constexpr auto flags =
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs;

		if (ImGui::Begin("##intro", nullptr, flags))
		{
			draw::rect_filled(pos, { pos.x + size.x, pos.y + size.y }, IM_COL32(0, 0, 0, 255));

			if (frame)
			{
				const float scale = std::max(size.x / static_cast<float>(frame.width), size.y / static_cast<float>(frame.height));
				const ImVec2 video_size{ static_cast<float>(frame.width) * scale, static_cast<float>(frame.height) * scale };
				const ImVec2 video_pos{ pos.x + (size.x - video_size.x) * 0.5f, pos.y + (size.y - video_size.y) * 0.5f };
				draw::image(frame, video_pos, video_size, IM_COL32(255, 255, 255, 255));
			}
		}

		ImGui::End();
		ImGui::PopStyleVar(2);

		if (finished)
		{
			current = state::closing;
		}
	}

	bool playing()
	{
		return current == state::playing || current == state::closing;
	}

	void shutdown()
	{
		player.close();
		current = state::done;
	}
}
