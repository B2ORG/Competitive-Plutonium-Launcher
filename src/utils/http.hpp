#pragma once

namespace utils::http
{
	using progress_callback = std::function<bool(uint64_t downloaded, uint64_t total)>;

	bool has_internet_connection();
	std::string http_get(const std::string& url, const progress_callback& progress = {},
		std::chrono::milliseconds timeout = {});

	std::string http_post(const std::string& url, const std::string& body,
		const std::vector<std::string>& headers = {}, const progress_callback& progress = {});

	void download_file(const std::string& url, const std::filesystem::path& dest, const progress_callback& progress = {});
}
