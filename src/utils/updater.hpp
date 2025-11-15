#pragma once

namespace utils::updater
{
	std::string http_get(const std::string& url);
	void download_file(const std::string& url, const std::filesystem::path& dest);
	bool verify_file(const std::filesystem::path& path, const std::string& expected_hash);
}
