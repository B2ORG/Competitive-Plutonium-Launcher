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
		return profiles::save();
	}

	const std::string& save_error()
	{
		return profiles::save_error();
	}

	bool save_live(const user_config& settings)
	{
		return utils::io::write_file_atomically(get_config_path(), JS::serializeStruct(settings));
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

		// Decided before profiles load: the first start creates the Default profile, and a
		// self-update can restart the graphical launcher before the name prompt was answered.
		auto* l = launcher::get();
		if (!exists)
		{
			l->first_start_ = true;
		}

		// launcher-config.json is written once the first-start name prompt is answered
		if (profiles::load(valid, !l->first_start_ || l->headless_))
		{
			return true;
		}

		if (!exists)
		{
			if (l->headless_)
			{
				save();
			}
			return true;
		}

		return valid;
	}
}
