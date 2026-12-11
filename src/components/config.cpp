#include <std_include.hpp>

#include "config.hpp"

#include <utils/plutonium.hpp>
#include <utils/json_struct.hpp>

namespace config
{
	user_config info{};

	namespace
	{
		std::filesystem::path get_config_path()
		{
			return utils::plutonium::get_launcher_data_path() / "launcher-config.json";
		}
	}

	game_settings& get_game_settings(const std::string& id)
	{
		auto& entries = info.games;

		const auto it = std::ranges::find(entries, id, &game_settings::id);
		if (it != entries.end())
		{
			return *it;
		}

		return entries.emplace_back(game_settings{ id, {}, {}, false });
	}

	bool save()
	{
		const auto path = get_config_path();
		const auto json = JS::serializeStruct(info);
		auto temp = path;
		temp += std::format(".{}.tmp", GetCurrentProcessId());
		std::error_code error;
		std::filesystem::create_directories(path.parent_path(), error);
		if (error)
		{
			return false;
		}

		std::ofstream file(temp, std::ios::binary | std::ios::trunc);
		file.write(json.data(), static_cast<std::streamsize>(json.size()));
		file.close();
		if (file && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
		{
			return true;
		}
		std::filesystem::remove(temp, error);
		return false;
	}

	bool load()
	{
		const auto path = get_config_path();
		if (!utils::io::file_exists(path))
		{
			auto* l = launcher::get();
			l->first_start_ = true;
			// A self-update can restart the graphical launcher before the name prompt.
			if (l->headless_)
			{
				save();
			}
			return true;
		}

		try
		{
			const auto data = utils::io::read_file(path);
			JS::ParseContext context(data);
			context.parseTo(info);
		}
		catch (...)
		{
			return false;
		}

		return true;
	}
}
