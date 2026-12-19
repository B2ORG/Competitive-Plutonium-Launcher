#include <std_include.hpp>

#include "finally.hpp"
#include "plutonium.hpp"

#include <components/localization.hpp>

namespace utils::plutonium
{
	std::filesystem::path get_local_appdata()
	{
		static const auto appdata_path = []
		{
			PWSTR path;
			if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)))
			{
				throw std::runtime_error(localization::c_str(localization::entry::plutonium_err_appdata));
			}

			auto _ = utils::finally([&path]
			{
				CoTaskMemFree(path);
			});

			static auto appdata = std::filesystem::path(path);
			return appdata;
		}();

		return appdata_path;
	}

	namespace
	{
		std::filesystem::path normalize(std::filesystem::path path)
		{
			path = path.lexically_normal();
			if (!path.has_filename() && path.has_relative_path())
			{
				path = path.parent_path();
			}
			return path.make_preferred();
		}
	}

	std::filesystem::path get_launcher_data_path()
	{
		return get_local_appdata() / "Plutonium-oldstable";
	}

	std::filesystem::path get_regular_install_path()
	{
		return get_local_appdata() / "Plutonium";
	}

	std::filesystem::path get_install_path(const config::user_config& settings)
	{
		const auto& path = settings.plutonium_install_path;
		return path.empty() ? get_launcher_data_path() : io::path_from_utf8(path);
	}

	bool same_install_path(const std::filesystem::path& left, const std::filesystem::path& right)
	{
		const auto a = normalize(left);
		const auto b = normalize(right);
		std::error_code error;
		return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL
			|| std::filesystem::equivalent(left, right, error);
	}

	const char* install_path_error(const std::filesystem::path& path)
	{
		if (!path.is_absolute() || path.native().find(L'\0') != std::wstring::npos)
		{
			return localization::c_str(localization::entry::plutonium_err_absolute_folder);
		}
		if (same_install_path(path, get_regular_install_path()))
		{
			return localization::c_str(localization::entry::plutonium_err_separate_folder);
		}

		std::error_code error;
		if (!std::filesystem::is_directory(path / "bin", error)
			|| !std::filesystem::is_directory(path / "storage", error))
		{
			return localization::c_str(localization::entry::plutonium_err_empty_or_existing);
		}
		return nullptr;
	}

	const char* install_path_error(const config::user_config& settings)
	{
		if (settings.plutonium_install_path.empty())
		{
			return same_install_path(get_launcher_data_path(), get_regular_install_path())
				? localization::c_str(localization::entry::plutonium_err_default_is_regular)
				: nullptr;
		}

		try
		{
			return install_path_error(get_install_path(settings));
		}
		catch (const std::filesystem::filesystem_error&)
		{
			return localization::c_str(localization::entry::plutonium_err_invalid_folder);
		}
	}

	void require_install_path()
	{
		if (const auto* error = install_path_error())
		{
			throw std::runtime_error(error);
		}
	}
}
