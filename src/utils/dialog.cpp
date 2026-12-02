#include <std_include.hpp>

#include "dialog.hpp"
#include "string.hpp"

namespace utils::dialog
{
	std::optional<std::string> pick_folder(const HWND owner, const wchar_t* title, const std::string& initial_folder)
	{
		const auto folder = pick_folder_path(owner, title, string::convert(initial_folder));
		return folder ? std::optional{ string::convert(folder->native()) } : std::nullopt;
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

				if (!initial_folder.empty())
				{
					ComPtr<IShellItem> folder;
				if (SUCCEEDED(SHCreateItemFromParsingName(initial_folder.c_str(), nullptr, IID_PPV_ARGS(&folder))))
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
