#pragma once

#include <optional>

// Information about the PC for problem reports. Everything here is best effort:
// data Windows (or Wine) can't provide comes back empty instead of failing the report.
namespace utils::system_report
{
	using allocator = rapidjson::Document::AllocatorType;

	// needs COM initialized on the calling thread
	rapidjson::Value hardware(allocator& alloc);
	rapidjson::Value power_settings(allocator& alloc);

	// Application crash and hang events that mention a file in `path`, as XML documents.
	// Covers the UTC day of `local_time`, or the last 14 days without one.
	std::vector<std::string> crash_events(const std::filesystem::path& path,
		const std::optional<SYSTEMTIME>& local_time);
}
