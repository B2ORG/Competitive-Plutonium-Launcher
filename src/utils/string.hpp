#pragma once

template <class Type, size_t n>
constexpr auto ARRAY_COUNT(Type (&)[n]) { return n; }

namespace utils::string
{
	std::vector<std::string> split(const std::string& s, char delim);

	std::string to_lower(std::string text);
	std::string to_upper(std::string text);
	bool starts_with(const std::string& text, const std::string& substring);
	bool ends_with(const std::string& text, const std::string& substring);

	bool is_numeric(const std::string& text);

	std::string get_clipboard_data();

	void strip(const char* in, char* out, size_t max);
	void strip_material(const char* in, char* out, size_t max);

	std::string convert(const std::wstring& wstr);
	std::wstring convert(const std::string& str);

	// Settings hold text as UTF-8. Older versions saved some of it in the ANSI code page,
	// so text that isn't valid UTF-8 is read that way instead.
	std::wstring from_utf8(const std::string& text);
	std::string to_utf8(std::wstring_view text);

	std::string replace(std::string str, const std::string& from, const std::string& to);

	void trim(std::string& str);

	void copy(char* dest, size_t max_size, const char* src);

	bool compare(const char* a, const char* b);

	bool contains(const std::string& haystack, const char* needle);

	template <size_t Size>
	void copy(char (&dest)[Size], const char* src)
	{
		copy(dest, Size, src);
	}
}
