#include <std_include.hpp>

#include "http.hpp"
#include "finally.hpp"
#include "version.hpp"
#include "sha1.hpp"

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

		static size_t write_download(char* contents, size_t size, size_t count, void* dest)
		{
			const auto bytes = size * count;
			auto& stream = *static_cast<std::ostream*>(dest);
			return stream.write(contents, static_cast<std::streamsize>(bytes)) ? bytes : 0;
		}

		static int transfer_info_callback(void* userp, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t)
		{
			const auto& progress = *static_cast<const progress_callback*>(userp);
			return progress(now > 0 ? now : 0, total > 0 ? total : 0) ? 0 : 1;
		}

		std::string perform(CURL* curl, const std::string& url, const progress_callback& progress,
			long* status_code = nullptr, std::ostream* download = nullptr)
		{
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			std::vector<char> buffer;
			if (download)
			{
				curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_download);
				curl_easy_setopt(curl, CURLOPT_WRITEDATA, download);
			}
			else
			{
				curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
				curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);
			}

			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
			curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
			curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
			curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
			curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
			curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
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

		int abort_probe_if_done(void* userdata, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
		{
			return static_cast<const std::atomic<bool>*>(userdata)->load() ? 1 : 0;
		}

		bool probe_connectivity(const char* url, const std::atomic<bool>& done)
		{
			CURL* curl = curl_easy_init();
			if (!curl)
			{
				printf("http: connectivity check: curl_easy_init failed (curl_global_init missing?)\n");
				return false;
			}

			char error[CURL_ERROR_SIZE]{};

			curl_easy_setopt(curl, CURLOPT_URL, url);
			curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, "plutonium-launcher");
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
			curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L); // we're running on worker threads
			curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
			curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
			curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, abort_probe_if_done);
			curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &done);

			const auto result = curl_easy_perform(curl);

			long status_code = 0;
			double connect_time = 0.0;
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);
			curl_easy_getinfo(curl, CURLINFO_CONNECT_TIME, &connect_time);
			curl_easy_cleanup(curl);

			const auto reached = result == CURLE_OK || connect_time > 0.0;

			if (result != CURLE_ABORTED_BY_CALLBACK)
			{
				printf("http: connectivity check %s: %s (curl %d: %s, http %ld, connected after %.2fs%s%s)\n",
					url, reached ? "reachable" : "FAILED",
					static_cast<int>(result), curl_easy_strerror(result), status_code, connect_time,
					error[0] ? ", " : "", error);
			}

			return reached;
		}

		bool probe_all(const std::vector<const char*>& urls)
		{
			std::atomic<bool> online{ false };
			std::vector<std::thread> threads;

			for (const auto* url : urls)
			{
				threads.emplace_back([&online, url]
				{
					if (probe_connectivity(url, online))
					{
						online = true;
					}
				});
			}

			for (auto& thread : threads)
			{
				thread.join();
			}

			return online;
		}
	}

	bool has_internet_connection()
	{
		const std::vector<const char*> urls{
			"https://cdn.plutoniummod.com/updater/oldstable/info.json",
#ifndef CPL_MANIFEST_TOOLS
			"https://b2.wtf/",
#endif
			"https://cp.cloudflare.com/generate_204",
			"https://connectivitycheck.gstatic.com/generate_204",
		};

		constexpr auto attempts = 2;

		for (auto attempt = 1; attempt <= attempts; ++attempt)
		{
			if (probe_all(urls))
			{
				return true;
			}

			printf("http: no connectivity (attempt %d/%d)\n", attempt, attempts);

			if (attempt < attempts)
			{
				std::this_thread::sleep_for(std::chrono::seconds(1));
			}
		}

		return false;
	}


	std::string http_get(const std::string& url, const progress_callback& progress, const std::chrono::milliseconds timeout)
	{
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			throw std::runtime_error("Failed to init curl");
		}

		if (timeout.count() > 0)
		{
			curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(timeout.count()));
		}
		const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> session(curl, curl_easy_cleanup);
		return perform(curl, url, progress);
	}

	std::string http_post(const std::string& url, const std::string& body,
		const std::vector<std::string>& headers, const progress_callback& progress)
	{
		// One worker checks multiple packages for a game. Reset request options
		// between POSTs while retaining that worker's connection pool.
		thread_local std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> session(curl_easy_init(), curl_easy_cleanup);
		auto* curl = session.get();
		if (!curl) throw std::runtime_error("Failed to init curl");

		curl_slist* header_list = nullptr;
		for (const auto& header : headers)
		{
			header_list = curl_slist_append(header_list, header.c_str());
		}

		const std::unique_ptr<curl_slist, void(*)(curl_slist*)> header_guard(header_list, curl_slist_free_all);

		const auto reset = utils::finally([&] { curl_easy_reset(curl); });
		curl_easy_setopt(curl, CURLOPT_POST, 1L);
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
		curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
		curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

		long status_code = 0;
		auto response = perform(curl, url, progress, &status_code);

		if (status_code != 200)
		{
			throw std::runtime_error("The server answered with HTTP " + std::to_string(status_code));
		}

		return response;
	}

	void download_file(const std::string& url, const std::filesystem::path& dest, const progress_callback& progress)
	{
		// Avoid keeping entire archives (and a second copy) in Win32 address space.
		if (!io::write_stream_atomically(dest, [&](std::ostream& out)
		{
			auto* curl = curl_easy_init();
			if (!curl) throw std::runtime_error("Failed to init curl");
			const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> session(curl, curl_easy_cleanup);
			perform(curl, url, progress, nullptr, &out);
		}))
		{
			throw std::runtime_error("Failed to save download");
		}
	}
}
