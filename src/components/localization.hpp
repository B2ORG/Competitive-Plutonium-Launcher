#pragma once

#include <localization_data.hpp>

#include <format>
#include <string>
#include <string_view>

#include <utils/string.hpp>

namespace localization
{
	language current();
	void set_language(language lang);
	void set_language(std::string_view code);

	language language_from_code(std::string_view code);
	std::string_view language_code(language lang);
	std::string_view language_display_name(language lang);

	// Returned views always point to null-terminated static string literals in rodata.
	std::string_view get(language lang, entry id);
	std::string_view get(entry id);
	const char* c_str(entry id);
	std::wstring get_wide(entry id);

	namespace detail
	{
		std::string vformat_entry(entry id, std::format_args args);
	}

	template <typename... Args>
	std::string format(const entry id, const Args&... args)
	{
		return detail::vformat_entry(id, std::make_format_args(args...));
	}

	template <typename... Args>
	std::wstring format_wide(const entry id, const Args&... args)
	{
		return utils::string::from_utf8(format(id, args...));
	}
}
