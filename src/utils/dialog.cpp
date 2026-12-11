#include <std_include.hpp>

#include "dialog.hpp"
#include "string.hpp"

namespace utils::dialog
{
	namespace
	{
		// The shell rejects forward slashes, and the launcher stores some folders that way
		// (e.g. Steam-detected game folders), so normalize the path. If the folder is gone,
		// start from the closest parent that still exists.
		std::filesystem::path get_start_folder(const std::filesystem::path& folder)
		{
			if (folder.empty())
			{
				return {};
			}

			auto current = folder.lexically_normal().make_preferred();
			std::error_code ec;
			while (!current.empty() && !std::filesystem::is_directory(current, ec))
			{
				const auto parent = current.parent_path();
				if (parent == current)
				{
					return {};
				}
				current = parent;
			}

			return current;
		}
	}

	std::optional<std::string> pick_folder(const HWND owner, const wchar_t* title, const std::string& initial_folder)
	{
		const auto folder = pick_folder_path(owner, title, string::from_utf8(initial_folder));
		return folder ? std::optional{ string::to_utf8(folder->native()) } : std::nullopt;
	}

	std::optional<std::filesystem::path> pick_folder_path(const HWND owner, const wchar_t* title,
		const std::filesystem::path& initial_folder)
	{
		using Microsoft::WRL::ComPtr;
		const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		std::optional<std::filesystem::path> result;

		{
			ComPtr<IFileOpenDialog> dialog;
			if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
			{
				DWORD options{};
				dialog->GetOptions(&options);
				dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
				dialog->SetTitle(title);

				// open where the current selection is, otherwise leave the dialog's default
				const auto start_folder = get_start_folder(initial_folder);
				if (!start_folder.empty())
				{
					ComPtr<IShellItem> folder;
					if (SUCCEEDED(SHCreateItemFromParsingName(start_folder.c_str(), nullptr, IID_PPV_ARGS(&folder))))
					{
						dialog->SetFolder(folder.Get());
					}
				}

				if (SUCCEEDED(dialog->Show(owner)))
				{
					ComPtr<IShellItem> item;
					PWSTR path{};

					if (SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
					{
						result = path;
						CoTaskMemFree(path);
					}
				}
			}
		}

		if (SUCCEEDED(com))
		{
			CoUninitialize();
		}

		return result;
	}
}
