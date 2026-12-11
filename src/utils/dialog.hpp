#pragma once

#include <optional>

namespace utils::dialog
{
	std::optional<std::string> pick_folder(HWND owner, const wchar_t* title, const std::string& initial_folder = {});
	std::optional<std::filesystem::path> pick_folder_path(HWND owner, const wchar_t* title,
		const std::filesystem::path& initial_folder);
}
