#include <std_include.hpp>

#include "config.hpp"
#include "profiles.hpp"

#include <utils/plutonium.hpp>
#include <utils/json_struct.hpp>

namespace config
{
	user_config info{};

	namespace
	{
		std::filesystem::path get_config_path()
		{
			return utils::plutonium::get_appdata_path() / "launcher-config.json";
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

	void save()
	{
		profiles::save();
	}

	bool save_live()
	{
		return utils::io::write_file_atomically(get_config_path(), JS::serializeStruct(info));
	}

	bool load()
	{
		const auto path = get_config_path();
		const auto exists = utils::io::file_exists(path);
		bool valid = false;
		try
		{
			if (exists)
			{
				const auto data = utils::io::read_file(path);
				JS::ParseContext context(data);
				user_config live;
				if (context.parseTo(live) == JS::Error::NoError)
				{
					info = std::move(live);
					valid = true;
				}
			}
		}
		catch (...)
		{
		}

		if (profiles::load(valid))
		{
			return true;
		}

		if (!exists)
		{
			save();
			launcher::get()->first_start_ = true;
			return true;
		}

		return valid;
	}
}
