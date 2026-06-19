#include <std_include.hpp>

#include "config.hpp"

#include <utils/plutonium.hpp>

namespace components::config
{
	namespace
	{
		std::filesystem::path get_game_folder()
		{
			const auto config_path = utils::plutonium::get_appdata_path() / "config.json";

			if (!std::filesystem::exists(config_path))
			{
				throw std::runtime_error("Plutonium config.json not found");
			}

			const auto json = utils::io::read_file(config_path);
			rapidjson::Document doc;
			doc.Parse(json.c_str());

			if (doc.HasParseError())
			{
				throw std::runtime_error("Config parse error (1)");
			}

			if (!doc.IsObject() || !doc.HasMember("t5Path"))
			{
				throw std::runtime_error("t5Path missing in Plutonium config.json");
			}

			return doc["t5Path"].GetString();
		}

		void get_username(const std::string& prompt, std::string& target)
		{
			while (target.empty())
			{
				std::cout << prompt;
				std::getline(std::cin, target);

				// if its empty, keep trying to get a value
				if (target.empty())
				{
					printf("Value cannot be blank. Please try again.\n");
				}
			}
		}

		void write_config(const std::filesystem::path& path, const runner_info& info)
		{
			rapidjson::Document doc;
			doc.SetObject();
			auto& alloc = doc.GetAllocator();

			// the in-game name
			doc.AddMember("username", rapidjson::Value(info.username.c_str(), alloc), alloc);

			// parse the extra args if any at all
			rapidjson::Value arr(rapidjson::kArrayType);
			for (const auto& arg : info.extra_args)
			{
				arr.PushBack(rapidjson::Value(arg.c_str(), alloc), alloc);
			}
			doc.AddMember("extra_args", arr, alloc);

			// write to the actual file
			rapidjson::StringBuffer buffer;
			rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
			doc.Accept(writer);

			utils::io::write_file(path, buffer.GetString());
		}
	}

	runner_info read_config(const std::filesystem::path& config_path)
	{
		runner_info info{};

		if (utils::io::file_exists(config_path))
		{
			const auto json = utils::io::read_file(config_path);

			rapidjson::Document doc;
			doc.Parse(json.c_str());

			if (doc.HasParseError())
			{
				throw std::runtime_error("Config parse error (2)");
			}

			if (!doc.IsObject())
			{
				throw std::runtime_error("Invalid config file");
			}

			if (doc.HasMember("username") &&
				doc["username"].IsString())
			{
				info.username = doc["username"].GetString();
			}
			else
			{
				info.username = "Unknown Soldier"; // default
			}

			if (doc.HasMember("extra_args") && doc["extra_args"].IsArray())
			{
				for (auto& v : doc["extra_args"].GetArray())
				{
					if (!v.IsString())
					{
						continue;
					}

					info.extra_args.push_back(v.GetString());
				}
			}
		}

		// Only prompt if missing
		if (info.username.empty())
		{
			get_username("Enter the name you want to use in-game: ", info.username);
			write_config(config_path, info);
		}

		info.game_folder = get_game_folder();
		return info;
	}
}
