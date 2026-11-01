
#pragma once

namespace tools
{
	struct tool
	{
		std::string game_id;
		std::string name;
		std::string hash;
		std::filesystem::path install_path;
		std::string download_url;
		std::string categories;
	};

	enum class state
	{
		unavailable,
		ready,
		update_available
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

	std::vector<tool_info> get_tools(const std::string& game_id);
	void download(const tool& t);
}
