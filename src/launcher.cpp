#include <std_include.hpp>

#include "launcher.hpp"
#include "resource.hpp"

#include "components/updater.hpp"
#include "components/window.hpp"
#include "components/migrator.hpp"
#include "components/steam_shortcuts.hpp"
#include "components/dxvk.hpp"
#include "components/tools.hpp"
#include "components/localization.hpp"

#include "ui/intro.hpp"
#include "ui/title_bar.hpp"
#include "ui/game_list.hpp"
#include "ui/game_page.hpp"
#include "ui/onboarding.hpp"
#include "ui/settings.hpp"
#include "ui/profiles.hpp"
#include "ui/reporter.hpp"
#include "ui/overlay.hpp"

#include <utils/http.hpp>
#include <utils/plutonium.hpp>

namespace launcher
{
	static std::vector<game*> supported_games
	{
		new game
		{
			"t4", "World at War", "t4sp",
			IDR_WAW_ICON,
			IM_COL32(146, 196, 252, 255), // smurfs
			"CoDWaW.exe",
			"Call of Duty World at War",
			L"https://www.twitch.tv/directory/category/call-of-duty-world-at-war"
		},
		new game
		{
			"t5", "Black Ops", "t5sp",
			IDR_BO1_ICON,
			IM_COL32(59, 130, 246, 255), // doc hudson
			"BlackOps.exe",
			"Call of Duty Black Ops",
			L"https://www.twitch.tv/directory/category/call-of-duty-black-ops"
		},
		new game
		{
			"t6", "Black Ops II", "t6zm",
			IDR_BO2_ICON,
			IM_COL32(249, 115, 22, 255), // garfield
			"t6zm.exe",
			"Call of Duty Black Ops II",
			L"https://www.twitch.tv/directory/category/call-of-duty-black-ops-ii"
		},
	};

	namespace
	{
		bool pluto_update_pending = false;
#if defined(CPL_MANIFEST_TOOLS) && !defined(DEBUG)
		bool self_check_pending = false;
#endif

		void open_console()
		{
			if (!AllocConsole())
			{
				return;
			}

			FILE* f;
			freopen_s(&f, "CONOUT$", "w", stdout);
			freopen_s(&f, "CONOUT$", "w", stderr);
			freopen_s(&f, "CONIN$", "r", stdin);

			std::ios::sync_with_stdio(true);
			std::cout.clear(); std::cerr.clear(); std::cin.clear();
		}

		void draw()
		{
#ifdef CPL_MANIFEST_TOOLS
			if (updater::pluto::deferred() && !updater::pluto::updating() && !tools::game_running())
				pluto_update_pending = true;
#endif
			if (pluto_update_pending && !overlay::busy())
			{
#ifdef CPL_MANIFEST_TOOLS
				get()->begin_startup_checks();
#endif
				updater::pluto::start();
				pluto_update_pending = false;
			}

			steam_shortcuts::retry_pending();

			// after the Plutonium update has started, so it gets the background slot first
			if (!pluto_update_pending)
			{
#if defined(CPL_MANIFEST_TOOLS) && !defined(DEBUG)
				if (self_check_pending && !get()->checking_updates() && !updater::pluto::updating()
					&& !overlay::busy(overlay::task_slot::launcher_check) && !overlay::busy() && !tools::game_running())
				{
					self_check_pending = false;
					updater::self::finish_check();
				}
#endif
				tools::run_queued();
				dxvk::run_queued();
			}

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
					if (!pluto_update_pending)
					{
						if (!onboarding::pending())
						{
							game_list::draw();
							ImGui::SetCursorPos({ game_list::sidebar_width, title_bar::title_bar_height });
							game_page::draw();
							settings::draw();
							profiles_ui::draw();
							reporter_ui::draw();
						}
						else if (!overlay::busy())
						{
							onboarding::draw();
						}
					}
					overlay::draw();
				}
			}

			ImGui::End();
			ImGui::PopStyleVar(2);
		}
	}

	void set_game_selection(const std::string& id)
	{
		const auto it = std::ranges::find(supported_games, id, &game::id);
		get()->current_game_ = it == supported_games.end() ? supported_games.front() : *it;
	}

	std::vector<game*> launcher::get_supported_games()
	{
		return supported_games;
	}

	bool launcher::on_startup() const
	{
		if (!config::load())
		{
			config::save();
		}

		localization::set_language(config::info.language);

		if (!this->headless_)
		{
			onboarding::begin(this->first_start_);
		}

		if (config::info.show_debug_console)
		{
			open_console();
		}

#ifdef CPL_MANIFEST_TOOLS
		// Try each service independently without waiting for a connectivity probe.
		get()->online_ = true;
#else
		get()->online_ = utils::http::has_internet_connection();
		printf("Launcher is %s.\n", get()->online_ ? "online" : "offline");
#endif

		// set last game played (technically selected) from the config
		set_game_selection(config::info.last_game);
		steam_shortcuts::sync();
		tools::queue_reconcile();
		dxvk::queue_startup();

		// copy over the player's configs
		// TODO: remove this after a bit of time
		if (!config::info.migrated_pluto_files)
		{
			config::info.migrated_pluto_files = migrator::run();
		}

		// setup the window
		const auto scr_width = static_cast<float>(GetSystemMetrics(SM_CXSCREEN));
		const auto scr_height = static_cast<float>(GetSystemMetrics(SM_CYSCREEN));

		constexpr auto win_scale = 0.65f;
		constexpr auto min_aspect = 4.0f / 3.0f;
		constexpr auto max_aspect = 16.0f / 9.0f;
		const auto aspect = std::clamp(scr_width / scr_height, min_aspect, max_aspect);

		const auto win_width = std::min(scr_width * win_scale, scr_height * win_scale * aspect);
		const auto win_height = win_width / aspect;

		if (!window::create(L"Competitive Plutonium Launcher",
			static_cast<int>(std::round(win_width)), static_cast<int>(std::round(win_height))))
		{
			return false;
		}

		pluto_update_pending = true;
	#ifndef DEBUG
		if (get()->online_)
		{
#ifdef CPL_MANIFEST_TOOLS
			updater::self::start_check();
			self_check_pending = true;
#else
			overlay::run_task(std::string{ localization::get(localization::entry::launcher_updating) }, [](const overlay::progress& progress)
			{
				updater::self::run(progress);
			});
#endif
		}
	#endif

		if (this->first_start_ || config::info.show_startup_cinematic)
		{
			intro::start();
		}

		window::run(draw);
		return true;
	}

	void launcher::on_shutdown()
	{
		overlay::shutdown();
		if (!this->first_start_ || !onboarding::pending())
		{
			config::save();
		}
		intro::shutdown();
		window::destroy();
	}

	launcher* get()
	{
		static launcher instance;
		return &instance;
	}
}
