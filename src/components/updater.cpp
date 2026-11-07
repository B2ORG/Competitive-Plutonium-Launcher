#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "updater.hpp"

#include <utils/http.hpp>
#include <utils/sha1.hpp>
#include <utils/plutonium.hpp>
#include <version.hpp>

#define PLUTO_UPDATER_URL "https://cdn.plutoniummod.com/updater/oldstable/info.json"
#define B2_UPDATER_URL "https://b2.wtf/api/pluto-oldstable/launcher/" GIT_REVISION_STR

#undef GetObject

namespace updater
{
	namespace
	{
		bool report(const progress_callback& progress, const std::string& status, const float fraction)
		{
			return !progress || progress(status, fraction);
		}

		utils::http::progress_callback unknown_length(const progress_callback& progress, const std::string& status)
		{
			return [&progress, status](size_t, size_t)
			{
				return report(progress, status, -1.0f);
			};
		}

		std::filesystem::path with_suffix(std::filesystem::path path, const char* suffix)
		{
			path += suffix;
			return path;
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

	namespace pluto
	{
		bool should_ignore(const std::string& name)
		{
			// iw5 files
			if (name.starts_with("storage/iw5")
				|| name.starts_with("storage/demonware/18409")
				|| name == "games/iw5mp.exe"
				|| name == "games/iw5sp.exe")
			{
				return true;
			}

			// mp files
			if (name == "games/t4mp.exe"
				|| name == "games/t5mp.exe"
				|| name == "games/t6mp.exe")
			{
				return true;
			}

			// old launcher files
			if (name.starts_with("launcher/")
				|| name == "bin/plutonium-launcher-win32.exe"
				|| name == "bin/steam_api64.dll"
				|| name == "bin/AppCore.dll"
				|| name == "bin/WebCore.dll"
				|| name == "bin/VibeCheck.exe"
				|| name == "bin/Ultralight.dll"
				|| name == "bin/UltralightCore.dll")
			{
				return true;
			}

			return false;
		}

		pluto_cdn_info parse_cdn_info(const std::string& data)
		{
			rapidjson::Document doc;
			doc.Parse(data.c_str());

			if (doc.HasParseError())
			{
				throw std::runtime_error("Invalid JSON received from cdn.plutoniummod.com");
			}

			if (!doc.IsObject())
			{
				throw std::runtime_error("Updater response is not an object");
			}

			pluto_cdn_info info;
			info.product = doc["product"].GetString();
			info.revision = doc["revision"].GetUint();
			info.base_url = doc["baseUrl"].GetString();

			for (auto& f : doc["files"].GetArray())
			{
				file_info file;
				file.name = f["name"].GetString();
				file.hash = f["hash"].GetString();

				if (should_ignore(file.name))
				{
					continue;
				}

				info.files.push_back(std::move(file));
			}

			return info;
		}

		void run(const progress_callback& progress)
		{
			const auto base_path = utils::plutonium::get_appdata_path();

			const auto remote_json = utils::http::http_get(PLUTO_UPDATER_URL,
				unknown_length(progress, "Checking for updates..."));
			const auto remote_info = pluto::parse_cdn_info(remote_json);

		#ifdef DEBUG
			printf("Searching \"%ws\" for updates...\n", base_path.c_str());
		#endif

			// hashing every file takes a moment, so this part has its own progress
			std::vector<const file_info*> outdated;
			const auto total = static_cast<float>(remote_info.files.size());

			for (size_t i = 0; i < remote_info.files.size(); ++i)
			{
				const auto& file = remote_info.files[i];

				if (pluto::should_ignore(file.name))
				{
					continue;
				}

				if (!report(progress, std::format("Verifying {}", file.name), static_cast<float>(i) / total))
				{
					return;
				}

				if (!verify_file(base_path / file.name, file.hash))
				{
					outdated.push_back(&file);
				}
			}

			for (size_t i = 0; i < outdated.size(); ++i)
			{
				const auto& file = *outdated[i];
				const auto status = std::format("Updating {} ({}/{})", file.name, i + 1, outdated.size());

			#ifdef DEBUG
				printf("Updating \"%s\"\n", file.name.c_str());
			#endif

				// the bar covers all the files, each one fills its own share of it
				const auto file_progress = [&](const size_t now, const size_t size)
				{
					const auto part = size ? static_cast<float>(now) / static_cast<float>(size) : 0.0f;
					return report(progress, status, (static_cast<float>(i) + part) / static_cast<float>(outdated.size()));
				};

				if (!report(progress, status, static_cast<float>(i) / static_cast<float>(outdated.size())))
				{
					return;
				}

				utils::http::download_file(remote_info.base_url + file.hash, base_path / file.name, file_progress);
			}

		#ifdef DEBUG
			printf(outdated.empty() ? "No updates found...\n" : "Plutonium update finished...\n");
		#endif
		}
	}

	namespace self
	{
		void update_self(const self_cdn_info* info, utils::nt::library& self, const progress_callback& progress)
		{
			const auto path = self.get_path();
			const auto old_path = with_suffix(path, ".old");
			const auto new_path = with_suffix(path, ".new");

			const auto discard_download = [&]
			{
				if (utils::io::file_exists(new_path))
				{
					utils::io::remove_file(new_path);
				}
			};

			try
			{
				const auto status = std::string{ "Downloading launcher update" };

				utils::http::download_file(info->url, new_path, [&](const size_t now, const size_t size)
				{
					return report(progress, status, size ? static_cast<float>(now) / static_cast<float>(size) : -1.0f);
				});
			}
			catch (...)
			{
				discard_download();

			#ifdef DEBUG
				printf("Could not update the launcher...\n");
			#endif

				return;
			}

			// safety checks
			if (!report(progress, "Verifying launcher update", -1.0f)
				|| utils::io::file_size(new_path) != info->size
				|| !verify_file(new_path, info->sha1))
			{
			#ifdef DEBUG
				printf("erm...\n");
			#endif

				discard_download();
				return;
			}

			report(progress, "Installing launcher update", -1.0f);

			// a running exe can be renamed but not overwritten
			utils::io::move_file(path, old_path);
			utils::io::move_file(new_path, path);

			if (!utils::io::file_exists(path))
			{
				utils::io::move_file(old_path, path);

			#ifdef DEBUG
				printf("Could not install the launcher update...\n");
			#endif

				return;
			}

			utils::nt::relaunch_self();
			utils::nt::terminate();
		}

		self_cdn_info* parse_cdn_info(const std::string& data)
		{
			rapidjson::Document doc;
			doc.Parse(data.c_str());

			if (doc.HasParseError())
			{
				throw std::runtime_error("Invalid JSON received from b2.wtf");
			}

			if (!doc.IsObject())
			{
				throw std::runtime_error("Updater response is not an object");
			}

			auto obj = doc.GetObject();
			const auto valid = obj.HasMember("version")
				&& obj.HasMember("sha1")
				&& obj.HasMember("size")
				&& obj.HasMember("url")
				&& obj.HasMember("released_at");

			if (!valid)
			{
				return nullptr;
			}

			const auto version = obj["version"].GetString();
			const auto hash = obj["sha1"].GetString();
			const auto size = obj["size"].GetUint();
			const auto url = obj["url"].GetString();
			const auto released_at = obj["released_at"].GetString();

			return new self_cdn_info{ version, hash, size, url, released_at };
		}

		void run(const progress_callback& progress)
		{
			utils::nt::library self{};

			// remove leftovers from a previous update
			for (const auto* suffix : { ".old", ".new" })
			{
				const auto leftover = with_suffix(self.get_path(), suffix);
				if (utils::io::file_exists(leftover))
				{
					utils::io::remove_file(leftover);
				}
			}

			if (!utils::http::has_internet_connection())
			{
			#ifdef DEBUG
				printf("No internet connection, skipping the launcher update check...\n");
			#endif

				return;
			}

			const auto remote_json = utils::http::http_get(B2_UPDATER_URL,
				unknown_length(progress, "Checking for launcher updates..."));

			// no update found
			if (remote_json.empty())
			{
				return;
			}

			const std::unique_ptr<const self_cdn_info> cdn_info(parse_cdn_info(remote_json));

			if (!cdn_info)
			{
			#ifdef DEBUG
				printf("Failed to check for self updates... didn't have all the info\n");
			#endif

				return;
			}

			const auto hash_matches = verify_file(self.get_path(), cdn_info->sha1);
			if (!hash_matches)
			{
				update_self(cdn_info.get(), self, progress);
			}
		}
	}
}
