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
		game* current_game_;
	};

	launcher* get();
	void set_game_selection(const std::string& id);
}
