#include <std_include.hpp>

#include "localization.hpp"

namespace localization
{
	namespace
	{
		std::atomic<language> active_language{ language::en };

		constexpr size_t language_count = static_cast<size_t>(language::count);
		constexpr size_t entry_count = static_cast<size_t>(entry::count);

		size_t clamp_language(const language lang)
		{
			const auto idx = static_cast<size_t>(lang);
			return idx < language_count ? idx : 0;
		}

		bool equals_ignore_case(const std::string_view a, const std::string_view b)
		{
			if (a.size() != b.size())
			{
				return false;
			}

			for (size_t i = 0; i < a.size(); ++i)
			{
				const auto ca = static_cast<unsigned char>(a[i]);
				const auto cb = static_cast<unsigned char>(b[i]);
				const auto la = (ca >= 'A' && ca <= 'Z') ? static_cast<unsigned char>(ca + ('a' - 'A')) : ca;
				const auto lb = (cb >= 'A' && cb <= 'Z') ? static_cast<unsigned char>(cb + ('a' - 'A')) : cb;
				if (la != lb)
				{
					return false;
				}
			}

			return true;
		}

		std::optional<language> find_language_by_code(const std::string_view code)
		{
			for (size_t i = 0; i < language_count; ++i)
			{
				if (equals_ignore_case(language_codes[i], code))
				{
					return static_cast<language>(i);
				}
			}

			return std::nullopt;
		}
	}

	language current()
	{
		return active_language.load(std::memory_order_relaxed);
	}

	void set_language(const language lang)
	{
		active_language.store(static_cast<language>(clamp_language(lang)), std::memory_order_relaxed);
	}

	void set_language(const std::string_view code)
	{
		set_language(language_from_code(code));
	}

	language language_from_code(const std::string_view code)
	{
		if (const auto match = find_language_by_code(code))
		{
			return *match;
		}

		if (equals_ignore_case(code, "pt")
			|| equals_ignore_case(code, "pt-br")
			|| equals_ignore_case(code, "pt_br"))
		{
			if (const auto ptbr = find_language_by_code("ptbr"))
			{
				return *ptbr;
			}
		}

		return language::en;
	}

	std::string_view language_code(const language lang)
	{
		return language_codes[clamp_language(lang)];
	}

	std::string_view language_display_name(const language lang)
	{
		return get(lang, entry::lang_name);
	}

	std::string_view get(const language lang, const entry id)
	{
		const auto entry_idx = static_cast<size_t>(id);
		if (entry_idx >= entry_count)
		{
			return {};
		}

		return table[clamp_language(lang)][entry_idx];
	}

	std::string_view get(const entry id)
	{
		return get(current(), id);
	}

	const char* c_str(const entry id)
	{
		const auto text = get(id);
		return text.empty() ? "" : text.data();
	}

	std::wstring get_wide(const entry id)
	{
		return utils::string::from_utf8(get(id));
	}

	namespace detail
	{
		std::string vformat_entry(const entry id, const std::format_args args)
		{
			const auto localized = get(id);
			try
			{
				return std::vformat(localized, args);
			}
			catch (const std::format_error&)
			{
				try
				{
					return std::vformat(get(language::en, id), args);
				}
				catch (const std::format_error&)
				{
					return std::string{ localized };
				}
			}
		}
	}
}
