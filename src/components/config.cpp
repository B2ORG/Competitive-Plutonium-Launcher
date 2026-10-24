#include <std_include.hpp>

#include "config.hpp"

#include <utils/plutonium.hpp>
#include <utils/json_struct.hpp>

namespace config
{
	user_config info{};

	namespace
	{
		user_config get_default_config()
		{
			return
			{
				{}, {},
				{
					{ "t4", {}, {}, false },
					{ "t5", {}, {}, false },
					{ "t6", {}, {}, false },
				},
				true
			};
		}

		std::filesystem::path get_config_path()
		{
			return utils::plutonium::get_appdata_path() / "launcher-config.json";
		}
	}

	game_info& get_game_info(const std::string& slug)
	{
		auto& entries = info.game_settings;

		const auto it = std::ranges::find(entries, slug, &game_info::slug);
		if (it != entries.end())
		{
			return *it;
		}

		return entries.emplace_back(game_info{ slug, {}, {}, false });
	}

	void save_defaults()
	{
		info = get_default_config();
		save();
	}

	void save()
	{
		const auto path = get_config_path();
		const auto json = JS::serializeStruct(info);
		utils::io::write_file(path, json);
	}

	bool load()
	{
		const auto path = get_config_path();
		if (!utils::io::file_exists(path))
		{
			save_defaults();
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
