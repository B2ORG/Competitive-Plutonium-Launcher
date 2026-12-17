#pragma once

#include <components/localization.hpp>

namespace utils::steam
{
	class client_running : public std::runtime_error
	{
	public:
		client_running()
			: std::runtime_error(localization::c_str(localization::entry::steam_err_client_running))
		{
		}
	};

	bool under_wine();
	std::filesystem::path wine_home();
	std::filesystem::path shortcut_root();
	bool is_client_running(const std::filesystem::path& root);

	struct shortcut
	{
		std::string batch, name;

		std::string cmd_options() const
		{
			return "/d /c \".\\" + batch + '"';
		}
	};

	void sync_shortcuts(const std::filesystem::path& directory, const std::vector<shortcut>& shortcuts,
		const std::function<bool(std::string_view)>& is_managed_batch);
}
