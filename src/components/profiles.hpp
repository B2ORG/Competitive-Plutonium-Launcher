#pragma once

namespace profiles
{
	struct entry
	{
		unsigned int id = 0;
		std::string name;

		JS_OBJ(id, name);
	};

	struct index
	{
		unsigned int active = 0;
		unsigned int next_id = 1;
		std::vector<entry> entries;
		bool migrated_pluto_files = false;

		JS_OBJ(active, next_id, entries, migrated_pluto_files);
	};

	bool load(bool live_config_valid);
	bool save();

	index list();
	unsigned int create(std::string name);
	void rename(unsigned int id, std::string name);
	void remove(unsigned int id);
	bool switching_blocked();
	void switch_to(unsigned int id);
	void apply_switched_config(const config::user_config& previous);
}
