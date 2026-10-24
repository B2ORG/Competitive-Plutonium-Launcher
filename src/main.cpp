#include <std_include.hpp>

#include "components/updater.hpp"
#include "components/window.hpp"

#include "components/ui/intro.hpp"
#include "components/ui/title_bar.hpp"
#include "components/ui/game_list.hpp"
#include "components/ui/game_page.hpp"
#include "components/ui/settings.hpp"

#include <utils/http.hpp>

namespace
{
	void draw_launcher()
	{
		const auto& io = ImGui::GetIO();

		ImGui::SetNextWindowPos({ 0, 0 });
		ImGui::SetNextWindowSize(io.DisplaySize);

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

		constexpr auto flags =
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus |
			ImGuiWindowFlags_NoSavedSettings;

		if (ImGui::Begin("##root", nullptr, flags))
		{
			title_bar::draw();

			if (intro::playing())
			{
				intro::draw();
			}
			else
			{
				game_list::draw();
				ImGui::SetCursorPos({ game_list::sidebar_width, title_bar::title_bar_height });
				game_page::draw();
				settings::draw();
			}
		}

		ImGui::End();
		ImGui::PopStyleVar(2);
	}

	void set_game_selection(const size_t& id)
	{
		game_page::current_game = &games::game_list.at(id);
		game_list::selected_game_id = id;
	}
}

int main()
{
#ifndef DEBUG
	if (utils::http::has_internet_connection())
	{
		updater::self::run();
	}
#endif

	if (!config::load())
	{
		config::save_defaults();
	}

	// set last game played from the config
	set_game_selection(config::info.last_played_id);

	const auto scr_width = GetSystemMetrics(SM_CXSCREEN);
	const auto scr_height = GetSystemMetrics(SM_CYSCREEN);
	const auto win_scale = 0.65f;
	const auto win_width = static_cast<int>(scr_width * win_scale);
	const auto win_height = static_cast<int>(scr_height * win_scale);

	if (!window::create(L"Competitive Pluto Launcher", win_width, win_height))
	{
		return -1;
	}

	if (config::info.show_startup_cinematic)
	{
		intro::start();
	}

	window::run(draw_launcher);

	// closed it

	config::save();
	intro::shutdown();
	window::destroy();

	return 0;
}

int __stdcall WinMain(HINSTANCE, HINSTANCE, PSTR, int)
{
	return main();
}
