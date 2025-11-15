#include <std_include.hpp>

#include "config.hpp"

namespace components::config
{
	namespace
	{
		void ensure_non_empty(const std::string& prompt, std::string& target)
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

		void write_config(const std::string& path, const runner_info& info)
		{
			rapidjson::Document doc;
			doc.SetObject();
			auto& alloc = doc.GetAllocator();

			// parse the name and game folder
			doc.AddMember("username", rapidjson::Value(info.username.c_str(), alloc), alloc);
			doc.AddMember("game_folder", rapidjson::Value(info.game_folder.c_str(), alloc), alloc);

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

			std::ofstream out(path);
			out << buffer.GetString();
		}
	}

	runner_info read_config(const std::string& config_path)
	{
		runner_info info{};

		if (std::filesystem::exists(config_path))
		{
			std::ifstream in(config_path);
			std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

			rapidjson::Document doc;
			doc.Parse(json.c_str());

			if (!doc.IsObject())
			{
				throw std::runtime_error("Invalid config file");
			}

			if (doc.HasMember("username"))
			{
				info.username = doc["username"].GetString();
			}

			if (doc.HasMember("game_folder"))
			{
				info.game_folder = doc["game_folder"].GetString();
			}

			if (doc.HasMember("extra_args") && doc["extra_args"].IsArray())
			{
				for (auto& v : doc["extra_args"].GetArray())
				{
					info.extra_args.push_back(v.GetString());
				}
			}
		}

		// Only prompt if missing
		if (info.username.empty() || info.game_folder.empty())
		{
			ensure_non_empty("Enter username: ", info.username);
			ensure_non_empty("Enter game folder path: ", info.game_folder);
			write_config(config_path, info);
		}

		return info;
	}
}
