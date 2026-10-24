#include <std_include.hpp>

#include "dialog.hpp"

namespace utils::dialog
{
	namespace
	{
		std::wstring to_wide(const std::string& text)
		{
			if (text.empty())
			{
				return {};
			}

			const auto length = static_cast<int>(text.size());
			const auto size = MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);

			std::wstring result(static_cast<size_t>(size), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), length, result.data(), size);

			return result;
		}

		std::string to_utf8(const wchar_t* text)
		{
			const auto size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
			if (size <= 1)
			{
				return {};
			}

			std::string result(static_cast<size_t>(size - 1), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);

			return result;
		}
	}

	std::optional<std::string> pick_folder(const HWND owner, const wchar_t* title, const std::string& initial_folder)
	{
		using Microsoft::WRL::ComPtr;
		const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		std::optional<std::string> result;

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
					if (SUCCEEDED(SHCreateItemFromParsingName(to_wide(initial_folder).c_str(), nullptr, IID_PPV_ARGS(&folder))))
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
						result = to_utf8(path);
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
