#pragma once

#include "localization.hpp"
#include "ui/overlay.hpp"
#ifdef CPL_MANIFEST_TOOLS
#include <utils/tool_manifest.hpp>
#else
#include <utils/b2.hpp>
#endif

namespace tools
{
#ifdef CPL_MANIFEST_TOOLS
	using tool = utils::tool_manifest::project;
	std::string catalog_message(const std::string& game_id);
	bool has_patch_update(const std::string& game_id);
	enum class catalog_state { loading, ready, unavailable };
	catalog_state catalog_status(const std::string& game_id);
	bool game_running();
	void update_download_settings(bool automatic_changed);
	std::optional<std::chrono::sys_seconds> last_catalog_refresh(const std::string& game_id);
	bool can_refresh_catalog();
	void refresh_catalog();
	void warm_shortcut(const config::user_config& settings, const std::string& game);
	// False if the opt-in raw script check could not finish.
	bool prepare_launch(const config::user_config& settings, const overlay::progress& progress, const std::string& game);
#else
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
#endif

	enum class state
	{
		loading,
		unavailable,
#ifdef CPL_MANIFEST_TOOLS
		delisted,
#endif
		ready,
		update_available,
		repair_available
	};

	struct tool_info
	{
#ifdef CPL_MANIFEST_TOOLS
		std::shared_ptr<const tool> def;
#else
		const tool* def = nullptr;
#endif
		state status = state::unavailable;
#ifdef CPL_MANIFEST_TOOLS
		std::string installed_version;
#else
		std::string version;
#endif
		bool installed = false;
		bool wanted = false;
#ifdef CPL_MANIFEST_TOOLS
		bool installed_affects_launch = false;
		bool affects_launch() const { return installed_affects_launch || def->affects_launch(); }
		bool needs_choice = false;
		bool legacy_repair = false;
		bool choose_repair = false;
		bool filtered_assets = false;

		bool can_repair() const { return (wanted || installed || legacy_repair || choose_repair) && status == state::repair_available; }

		// A withdrawn branch may have several replacements. Show it once for the project.
		struct retired_choice { std::string name, version; };
		std::vector<retired_choice> retired;

		bool outdated() const { return (installed && status == state::update_available) || !retired.empty(); }
#endif
	};

#ifndef CPL_MANIFEST_TOOLS
	struct remote_info
	{
		std::string checksum;
		std::string version;
		std::string download_url;
	};
#endif

	std::vector<tool_info> get_tools(const std::string& game_id);

	void set_wanted(const tool& t, bool wanted);

	bool migrate_selection(config::user_config& settings);
	void queue_reconcile();
	void run_queued();
	// `settings` is a copy when this runs off the UI thread
	std::string reconcile(const config::user_config& settings, bool online, const overlay::progress& progress,
		const std::string& update_game = {});
}
