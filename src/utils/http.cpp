#include <std_include.hpp>

#include "http.hpp"
#include "version.hpp"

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

		std::string perform(CURL* curl, const progress_callback& progress, long* status_code = nullptr)
		{
			std::vector<char> buffer;
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);

			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
			curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
			curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
			curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, "Comp-Pluto-Launcher/1.0");

			if (progress)
			{
				curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
				curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, transfer_info_callback);
				curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &progress);
			}

			const CURLcode res = curl_easy_perform(curl);

			long code = 0;
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);

			if (status_code)
			{
				*status_code = code;
			}

			curl_easy_cleanup(curl);

			if (res == CURLE_HTTP_RETURNED_ERROR)
			{
				throw std::runtime_error("The server answered with HTTP " + std::to_string(code));
			}

			if (res != CURLE_OK)
			{
				throw std::runtime_error("Curl failed: " + std::string(curl_easy_strerror(res)));
			}

			return std::string(buffer.begin(), buffer.end());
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

		curl_easy_setopt(curl, CURLOPT_URL, url.c_str());

		return perform(curl, progress);
	}

	std::string http_post(const std::string& url, const std::string& body,
		const std::vector<std::string>& headers, const progress_callback& progress)
	{
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			throw std::runtime_error("Failed to init curl");
		}

		curl_slist* header_list = nullptr;
		for (const auto& header : headers)
		{
			header_list = curl_slist_append(header_list, header.c_str());
		}

		const std::unique_ptr<curl_slist, void(*)(curl_slist*)> header_guard(header_list, curl_slist_free_all);

		curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
		curl_easy_setopt(curl, CURLOPT_POST, 1L);
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
		curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
		curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

		long status_code = 0;
		auto response = perform(curl, progress, &status_code);

		if (status_code != 200)
		{
			throw std::runtime_error("The server answered with HTTP " + std::to_string(status_code));
		}

		return response;
	}

	void download_file(const std::string& url, const std::filesystem::path& dest, const progress_callback& progress)
	{
		std::string body = http_get(url, progress);
		std::filesystem::create_directories(dest.parent_path());

		std::ofstream out(dest, std::ios::binary);
		out.write(body.data(), body.size());
	}
}
