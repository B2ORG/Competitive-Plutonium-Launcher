#include <std_include.hpp>

#include "http.hpp"

#pragma warning(push)
#pragma warning(disable: 4310)
#include "sha1.hpp"
#pragma warning(pop)

namespace utils::http
{
	namespace
	{
		static size_t write_callback(void* contents, size_t size, size_t nmemb, void* userp)
		{
			auto* buffer = static_cast<std::vector<char>*>(userp);
			buffer->insert(
				buffer->end(),
				static_cast<char*>(contents),
				static_cast<char*>(contents) + size * nmemb
			);

			return size * nmemb;
		}

		static int transfer_info_callback(void* userp, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t)
		{
			const auto& progress = *static_cast<const progress_callback*>(userp);
			return progress(static_cast<size_t>(now), static_cast<size_t>(total)) ? 0 : 1;
		}
	}

	bool has_internet_connection()
	{
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			return false;
		}

		curl_easy_setopt(curl, CURLOPT_URL, "https://cp.cloudflare.com/");
		curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 2L);
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 3L);
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);

		const auto result = curl_easy_perform(curl);

		long status_code = 0;
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);

		curl_easy_cleanup(curl);

		return result == CURLE_OK && status_code >= 200 && status_code < 400;
	}

	std::string http_get(const std::string& url, const progress_callback& progress)
	{
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			throw std::runtime_error("Failed to init curl");
		}

		std::vector<char> buffer;
		curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);

		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);

		if (progress)
		{
			curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
			curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, transfer_info_callback);
			curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &progress);
		}

		CURLcode res = curl_easy_perform(curl);
		curl_easy_cleanup(curl);

		if (res != CURLE_OK)
		{
			throw std::runtime_error("Curl failed: " + std::string(curl_easy_strerror(res)));
		}

		return std::string(buffer.begin(), buffer.end());
	}

	void download_file(const std::string& url, const std::filesystem::path& dest, const progress_callback& progress)
	{
		std::string body = http_get(url, progress);
		std::filesystem::create_directories(dest.parent_path());

		std::ofstream out(dest, std::ios::binary);
		out.write(body.data(), body.size());
	}

	bool verify_file(const std::filesystem::path& path, const std::string& expected_hash)
	{
		if (!std::filesystem::exists(path))
		{
			return false;
		}

		return SHA1::from_file(path) == expected_hash;
	}
}
