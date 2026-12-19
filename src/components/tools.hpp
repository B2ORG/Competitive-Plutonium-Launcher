#pragma once

#include "localization.hpp"
#include "ui/overlay.hpp"
#include <utils/b2.hpp>

namespace tools
{
	class remote_storage
	{
		using clock = std::chrono::steady_clock;

	public:
		std::optional<utils::b2::check_result> get(const std::string& hash) const;
		bool in_flight() const;

		void refresh(const std::vector<std::string>& wanted);
		void check(const std::vector<std::string>& hashes);

	private:
		static constexpr auto refresh_time = 10min;
		static constexpr auto retry_time = 30s;

		void fetch(const std::vector<std::string>& hashes, bool rethrow = false);

	private:
		mutable std::mutex mutex_;
		std::condition_variable condition_;

		std::unordered_map<std::string, utils::b2::check_result> cache_;

		clock::time_point last_success_{};
		clock::time_point last_failure_{};

		bool in_flight_ = false;
	};

	struct tool
	{
		std::string id;
		std::string game_id;
		std::string name;
		std::string hash;
		std::filesystem::path install_path;
		localization::entry description{};

		bool mandatory = false;

		std::string group;
		std::vector<std::string> compatible_with;

		std::filesystem::path extract_path;
	};

	struct local_tool
	{
		const tool* def = nullptr;
		bool installed = false;
		std::string hash;
	};

	enum class state
	{
		loading,
		unavailable,
		ready,
		update_available,
		repair_available
	};

	struct tool_info
	{
		const tool* def = nullptr;
		state status = state::unavailable;
		std::string version;
		bool installed = false;
		bool wanted = false;
	};

	struct remote_info
	{
		std::string checksum;
		std::string version;
		std::string download_url;
	};

	std::vector<tool_info> get_tools(const std::string& game_id);

	void set_wanted(const tool& t, bool wanted);

	bool migrate_selection(config::user_config& settings);
	void queue_reconcile();
	void run_queued();
	// `settings` is a copy when this runs off the UI thread
	std::string reconcile(const config::user_config& settings, bool online, const overlay::progress& progress,
		const std::string& update_game = {});
}
