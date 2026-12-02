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
		unsigned int legacy_shortcuts_profile = 1;

		JS_OBJ(active, next_id, entries, migrated_pluto_files, legacy_shortcuts_profile);
	};

	const std::filesystem::path& data_directory();
	bool load(bool live_config_valid);
	bool save();

	index list();
	// Reads the committed catalog and snapshots together for Steam reconciliation.
	void read_shortcut_settings(const std::function<void(const index&,
		const std::vector<config::user_config>&)>& sync);
	config::user_config load_for_launch(unsigned int id);
	std::string save_detected_game_folder(unsigned int id, const std::string& game_id, const std::string& folder);
	unsigned int create(std::string name);
	void rename(unsigned int id, std::string name);
	void remove(unsigned int id);
	bool switching_blocked();
	void switch_to(unsigned int id);
	void apply_switched_config(const config::user_config& previous);
}
