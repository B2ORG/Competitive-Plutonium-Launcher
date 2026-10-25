#pragma once

namespace launcher
{
	struct game
	{
		std::string slug, name, binary_name;
		int icon_id;
		ImU32 color;
		std::string vanilla_binary_name; // for compatibility mode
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
		game* current_game_;
	};

	launcher* get();
}
