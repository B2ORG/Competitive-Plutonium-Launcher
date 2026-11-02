#pragma once

#include "ui/overlay.hpp"

namespace tools
{
	struct tool
	{
		std::string id;
		std::string game_id;
		std::string name;
		std::string hash; // current hashes, we send it to b2 to trick this thing into installing it
		std::filesystem::path install_path;
		std::string description;
		bool mandatory;

		std::string group;
		std::vector<std::string> compatible_with;

		std::filesystem::path extract_path;
	};

	struct local_tool
	{
		const tool* def;
		bool installed;
		std::string hash; // normalized hash of what is on disk, empty if not installed or unreadable
	};

	enum class state
	{
		loading,
		unavailable,
		ready,
		update_available,
		repair_available
	};

	struct tool_info
	{
		const tool* def;
		state status;
		std::string version;
		bool installed;
	};

	struct remote_info
	{
		std::string checksum;
		std::string version;
		std::string download_url;
		bool update_available = false;
	};

	struct local_checksum
	{
		std::filesystem::file_time_type modified;
		std::uintmax_t size;
		std::string hash;
	};

	std::vector<tool_info> get_tools(const std::string& game_id);
	void uninstall(const tool& tool);
	void download(const tool& t);
	void update_installed(const std::string& game_id, const overlay::progress& progress);
}
