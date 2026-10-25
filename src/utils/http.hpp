#pragma once

namespace utils::http
{
	using progress_callback = std::function<bool(size_t downloaded, size_t total)>;

	bool has_internet_connection();
	std::string http_get(const std::string& url, const progress_callback& progress = {});
	void download_file(const std::string& url, const std::filesystem::path& dest, const progress_callback& progress = {});
	bool verify_file(const std::filesystem::path& path, const std::string& expected_hash);
}
