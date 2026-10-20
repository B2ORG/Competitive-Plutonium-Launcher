#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "pluto_updater.hpp"
#include "utils/updater.hpp"
#include "utils/plutonium.hpp"

namespace components::pluto_updater
{
	namespace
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

		cdn_info parse_cdn_info(const std::string& json)
		{
			rapidjson::Document doc;
			doc.Parse(json.c_str());

			if (doc.HasParseError())
			{
				throw std::runtime_error("Invalid JSON received from updater");
			}

			if (!doc.IsObject())
			{
				throw std::runtime_error("Updater response is not an object");
			}

			cdn_info info;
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
	}

	void run()
	{
		// rename it back to its original name, the updater will need to know this information
		bootstrapper::restore_name();

		const auto base_path = utils::plutonium::get_appdata_path();
		const auto* url = utils::plutonium::UPDATER_URL;
		const auto remote_json = utils::updater::http_get(url);
		const auto remote_info = parse_cdn_info(remote_json);
		auto has_updated = false;

		printf("Searching \"%ws\" for updates...\n", base_path.c_str());

		for (const auto& file : remote_info.files)
		{
			if (should_ignore(file.name))
			{
				continue;
			}

			auto local_path = base_path / file.name;
			bool outdated = !utils::updater::verify_file(local_path, file.hash);

			// if the file is outdated
			if (!std::filesystem::exists(local_path) || outdated)
			{
				has_updated = true;
				printf("Updating \"%s\"\n", file.name.c_str());
				utils::updater::download_file(remote_info.base_url + file.hash, local_path);
			}
		}

		printf(has_updated ? "Plutonium update finished...\n" : "No updates found...\n");
	}
}
