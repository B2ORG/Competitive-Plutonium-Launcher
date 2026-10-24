#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "updater.hpp"

#include <utils/http.hpp>
#include <utils/plutonium.hpp>

#define PLUTO_UPDATER_URL "https://cdn.plutoniummod.com/updater/oldstable/info.json"
#define B2_UPDATER_URL "https://b2.wtf/api/pluto-oldstable/launcher"

#undef GetObject

namespace updater
{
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

		void run()
		{
			// rename it back to its original name, the updater will need to know this information
			bootstrapper::restore_name();

			const auto base_path = utils::plutonium::get_appdata_path();
			const auto remote_json = utils::http::http_get(PLUTO_UPDATER_URL);
			const auto remote_info = pluto::parse_cdn_info(remote_json);

			printf("Searching \"%ws\" for updates...\n", base_path.c_str());

			auto has_updated = false;

			for (const auto& file : remote_info.files)
			{
				if (pluto::should_ignore(file.name))
				{
					continue;
				}

				auto local_path = base_path / file.name;
				bool outdated = !utils::http::verify_file(local_path, file.hash);

				// if the file is outdated
				if (!std::filesystem::exists(local_path) || outdated)
				{
					has_updated = true;
					printf("Updating \"%s\"\n", file.name.c_str());
					utils::http::download_file(remote_info.base_url + file.hash, local_path);
				}
			}

			printf(has_updated ? "Plutonium update finished...\n" : "No updates found...\n");
		}
	}

	namespace self
	{
		void update_self(const self_cdn_info* info, utils::nt::library& self)
		{
			// rename self
			const auto old_path = self.get_path();
			utils::io::move_file(self.get_path(), self.get_path().generic_string() + ".old");

			// dl the file
			try
			{
				utils::http::download_file(info->url, old_path);
			}
			catch (...)
			{
				utils::io::remove_file(old_path); // clear that out
				utils::io::move_file(self.get_path().generic_string() + ".old", old_path);
				printf("Could not update the launcher...\n");
				return;
			}

			// safety checks
			if (utils::io::file_size(old_path) != info->size
				|| !utils::http::verify_file(old_path, info->sha1))
			{
				printf("erm...\n");
				utils::io::remove_file(old_path); // clear that out
				utils::io::move_file(self.get_path().generic_string() + ".old", old_path);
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

		void run()
		{
			utils::nt::library self{};

			// remove .old binary, its outdated
			const auto old_file = self.get_path().generic_string() + ".old";
			if (utils::io::file_exists(old_file))
			{
				utils::io::remove_file(old_file);
			}

			const auto remote_json = utils::http::http_get(B2_UPDATER_URL);
			const auto* cdn_info = parse_cdn_info(remote_json);

			if (!cdn_info)
			{
				printf("Failed to check for self updates... didn't have all the info\n");
				return;
			}

			const auto hash_matches = utils::http::verify_file(self.get_path(), cdn_info->sha1);
			if (!hash_matches)
			{
				update_self(cdn_info, self);
			}
		}
	}
}
