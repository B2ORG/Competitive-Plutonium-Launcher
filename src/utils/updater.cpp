#include <std_include.hpp>

#include "updater.hpp"

#pragma warning(push)
#pragma warning(disable: 4310)
#include "sha1.hpp"
#pragma warning(pop)

namespace utils::updater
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
	}

	std::string http_get(const std::string& url)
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

		CURLcode res = curl_easy_perform(curl);
		curl_easy_cleanup(curl);

		if (res != CURLE_OK)
		{
			throw std::runtime_error("Curl failed: " + std::string(curl_easy_strerror(res)));
		}

		return std::string(buffer.begin(), buffer.end());
	}

	void download_file(const std::string& url, const std::filesystem::path& dest)
	{
		std::string body = http_get(url);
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
