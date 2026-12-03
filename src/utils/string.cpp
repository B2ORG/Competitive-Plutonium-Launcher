#include <std_include.hpp>

#include "string.hpp"
#include "nt.hpp"

namespace utils::string
{
	std::vector<std::string> split(const std::string& s, const char delim)
	{
		std::stringstream ss(s);
		std::string item;
		std::vector<std::string> elems;

		while (std::getline(ss, item, delim))
		{
			elems.push_back(item); // elems.push_back(std::move(item)); // if C++11 (based on comment from @mchiasson)
		}

		return elems;
	}

	std::string to_lower(std::string text)
	{
		std::transform(text.begin(), text.end(), text.begin(), [](const unsigned char input)
		{
			return static_cast<char>(std::tolower(input));
		});

		return text;
	}

	std::string to_upper(std::string text)
	{
		std::transform(text.begin(), text.end(), text.begin(), [](const unsigned char input)
		{
			return static_cast<char>(std::toupper(input));
		});

		return text;
	}

	bool starts_with(const std::string& text, const std::string& substring)
	{
		return text.find(substring) == 0;
	}

	bool ends_with(const std::string& text, const std::string& substring)
	{
		if (substring.size() > text.size()) return false;
		return std::equal(substring.rbegin(), substring.rend(), text.rbegin());
	}

	bool is_numeric(const std::string& text)
	{
		auto it = text.begin();
		while (it != text.end() && std::isdigit(static_cast<unsigned char>(*it)))
		{
			++it;
		}

		return !text.empty() && it == text.end();
	}

	std::string get_clipboard_data()
	{
		if (OpenClipboard(nullptr))
		{
			std::string data;

			auto* const clipboard_data = GetClipboardData(1u);
			if (clipboard_data)
			{
				auto* const cliptext = static_cast<char*>(GlobalLock(clipboard_data));
				if (cliptext)
				{
					data.append(cliptext);
					GlobalUnlock(clipboard_data);
				}
			}
			CloseClipboard();

			return data;
		}
		return {};
	}

	void strip(const char* in, char* out, size_t max)
	{
		assert(max);
		if (!in || !out) return;

		max--;
		size_t current = 0;
		while (*in != '\0' && current < max)
		{
			const auto color_index = (*(in + 1) - 48) >= 0xC ? 7 : (*(in + 1) - 48);

			if (*in == '^' && (color_index != 7 || *(in + 1) == '7'))
			{
				++in;
			}
			else
			{
				*out = *in;
				++out;
				++current;
			}

			++in;
		}

		*out = '\0';
	}

	void strip_material(const char* in, char* out, size_t max)
	{
		assert(max);
		if (!in || !out) return;

		size_t i = 0;
		while (*in != '\0' && i < max - 1)
		{
			if (*in != '$' && *in != '{' && *in != '}')
			{
				*out++ = *in;
				++i;
			}
			++in;
		}

		*out = '\0';
	}

	std::string convert(const std::wstring& wstr)
	{
		std::string result;
		result.reserve(wstr.size());

		for (const auto& chr : wstr)
		{
			result.push_back(static_cast<char>(chr));
		}

		return result;
	}

	std::wstring convert(const std::string& str)
	{
		std::wstring result;
		result.reserve(str.size());

		for (const auto& chr : str)
		{
			result.push_back(static_cast<wchar_t>(chr));
		}

		return result;
	}

	std::wstring from_utf8(const std::string_view text)
	{
		if (text.empty())
		{
			return {};
		}

		const auto size = static_cast<int>(text.size());
		UINT code_page = CP_UTF8;
		DWORD flags = MB_ERR_INVALID_CHARS;
		auto length = MultiByteToWideChar(code_page, flags, text.data(), size, nullptr, 0);
		if (!length)
		{
			// Older settings can contain a game folder stored in the system code page.
			code_page = CP_ACP;
			flags = 0;
			length = MultiByteToWideChar(code_page, flags, text.data(), size, nullptr, 0);
		}

		std::wstring result(length, L'\0');
		if (length)
		{
			MultiByteToWideChar(code_page, flags, text.data(), size, result.data(), length);
		}
		return result;
	}

	std::string to_utf8(const std::wstring_view text)
	{
		const auto size = static_cast<int>(text.size());
		const auto length = WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
		std::string result(length, '\0');
		if (length)
		{
			WideCharToMultiByte(CP_UTF8, 0, text.data(), size, result.data(), length, nullptr, nullptr);
		}
		return result;
	}

	std::string replace(std::string str, const std::string& from, const std::string& to)
	{
		if (from.empty())
		{
			return str;
		}

		size_t start_pos = 0;
		while ((start_pos = str.find(from, start_pos)) != std::string::npos)
		{
			str.replace(start_pos, from.length(), to);
			start_pos += to.length();
		}

		return str;
	}

	std::string& ltrim(std::string& str)
	{
		str.erase(str.begin(), std::find_if(str.begin(), str.end(), [](const unsigned char input)
		{
			return !std::isspace(input);
		}));

		return str;
	}

	std::string& rtrim(std::string& str)
	{
		str.erase(std::find_if(str.rbegin(), str.rend(), [](const  unsigned char input)
		{
			return !std::isspace(input);
		}).base(), str.end());

		return str;
	}

	void trim(std::string& str)
	{
		ltrim(rtrim(str));
	}

	void copy(char* dest, const size_t max_size, const char* src)
	{
		if (!max_size)
		{
			return;
		}

		for (size_t i = 0;; ++i)
		{
			if (i + 1 == max_size)
			{
				dest[i] = 0;
				break;
			}

			dest[i] = src[i];

			if (!src[i])
			{
				break;
			}
		}
	}

	bool compare(const char* a, const char* b)
	{
		return std::strcmp(a, b) == 0;
	}

	bool contains(const std::string& haystack, const char* needle)
	{
		if (!needle || !needle[0])
		{
			return true;
		}

		std::string h = haystack;
		std::string n = needle;

		std::transform(h.begin(), h.end(), h.begin(), ::tolower);
		std::transform(n.begin(), n.end(), n.begin(), ::tolower);

		return h.find(n) != std::string::npos;
	}
}
