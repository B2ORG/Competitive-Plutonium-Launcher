#pragma once

namespace utils::zip
{
	std::vector<std::filesystem::path> extract(const std::filesystem::path& archive,
		const std::filesystem::path& destination,
		const std::function<bool(size_t, size_t)>& progress = {});
}
