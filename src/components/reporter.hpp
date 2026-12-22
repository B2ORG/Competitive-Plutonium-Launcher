#pragma once

#include <optional>
#include <set>

// Built-in version of https://github.com/B2ORG/B2-PLUTONIUM-REPORTER: packs logs, crash dumps,
// configs, file checksums and PC information into a zip for whoever helps with a problem.
// The archive keeps the reporter's layout, so support can read both the same way.
namespace reporter
{
	// All files Plutonium wrote for one crash
	struct crash
	{
		std::string game_id;	// t4, t5, t6
		std::string mode;		// sp, mp, zm
		std::string revision;	// r5369
		SYSTEMTIME time{};		// local
		uint64_t size = 0;
		std::vector<std::filesystem::path> files;
	};

	struct install
	{
		std::filesystem::path root;
		bool has_crashdumps = false;
		std::set<std::string> games_with_logs;
		std::vector<crash> crashes; // newest first

		bool empty() const
		{
			return crashes.empty() && games_with_logs.empty();
		}
	};

	struct result
	{
		std::filesystem::path file;
		uint64_t size = 0;
		size_t unreadable_files = 0;
	};

	using progress_callback = std::function<bool(const std::string& status, float fraction)>;

	// Looks at the Plutonium folder these profile settings use, the active profile's by default.
	// The root is empty when Plutonium isn't installed there.
	install inspect(const config::user_config& settings = config::info);

	// Where the folder picker starts: the Downloads folder, empty without one.
	std::filesystem::path downloads_directory();

	// Runs for a while, call it off the UI thread. Throws when the report can't be written or
	// `progress` returns false. `problem` is null when the problem isn't a listed crash.
	result create(const install& source, const std::string& game_id, const crash* problem,
		const std::filesystem::path& directory, const progress_callback& progress);
}
