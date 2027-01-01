#pragma once

namespace launcher
{
	struct game
	{
		std::string id, name, binary_name;
		int icon_id;
		ImU32 color;
		std::string vanilla_binary_name; // for compatibility mode
		std::string steam_folder_name;
		const std::wstring twitch_category_url;
	};

	enum class launch_state
	{
		idle,
		checking_for_updates,
		launching,
		running
	};

	class launcher
	{
	public:
		~launcher() = default;

		bool on_startup() const;
		void on_shutdown();
		std::vector<game*> get_supported_games();

	public:
		bool online_ = false;
		bool first_start_ = false;
		bool headless_ = false;

		launch_state state_ = launch_state::idle;
		game* current_game_ = nullptr;
#ifdef CPL_MANIFEST_TOOLS
		std::chrono::steady_clock::time_point play_after_{};

		void begin_startup_checks()
		{
			play_after_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
		}

		bool checking_updates() const
		{
			return std::chrono::steady_clock::now() < play_after_;
		}
#endif
	};

	launcher* get();
	void set_game_selection(const std::string& id);
}
