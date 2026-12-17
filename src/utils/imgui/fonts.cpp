#include <std_include.hpp>

#include "fonts.hpp"
#include "resource.hpp"

namespace fonts
{
	namespace
	{
		std::vector<std::string> fallback_fonts;
		bool fallback_fonts_loaded = false;

		std::filesystem::path get_windows_fonts_dir()
		{
			wchar_t win_dir[MAX_PATH]{};
			const auto len = GetWindowsDirectoryW(win_dir, MAX_PATH);
			if (len == 0 || len >= MAX_PATH)
			{
				return {};
			}

			return std::filesystem::path{ win_dir } / L"Fonts";
		}

		void load_fallback_fonts()
		{
			if (fallback_fonts_loaded)
			{
				return;
			}
			fallback_fonts_loaded = true;

			const auto fonts_dir = get_windows_fonts_dir();
			if (fonts_dir.empty())
			{
				return;
			}

			const auto try_load = [&](const wchar_t* filename) -> bool
			{
				std::string data;
				if (!utils::io::read_file((fonts_dir / filename).wstring(), &data) || data.empty())
				{
					return false;
				}

				fallback_fonts.push_back(std::move(data));
				return true;
			};

			// Standard Windows system fonts providing Unicode symbols, Canadian Aboriginal Syllabics,
			// Vai, and Katakana/CJK glyphs (used e.g. by the Standard Galactic Alphabet localization).
			try_load(L"seguisym.ttf");
			try_load(L"gadugi.ttf");
			try_load(L"ebrima.ttf");

			for (const auto* cjk_font : { L"malgun.ttf", L"YuGothM.ttc", L"msyh.ttc", L"msgothic.ttc" })
			{
				if (try_load(cjk_font))
				{
					break;
				}
			}
		}

		void merge_fallback_fonts(const float base_size)
		{
			load_fallback_fonts();

			auto* atlas = ImGui::GetIO().Fonts;
			for (auto& data : fallback_fonts)
			{
				ImFontConfig config{};
				config.MergeMode = true;
				config.FontDataOwnedByAtlas = false;

				atlas->AddFontFromMemoryTTF(
					data.data(),
					static_cast<int>(data.size()),
					base_size,
					&config);
			}
		}
	}

	std::array<ImFont*, static_cast<size_t>(font_type::count)> loaded{};

	ImFont* load(const font_type type, const int resource_id, const float base_size)
	{
		const auto module = GetModuleHandleW(nullptr);
		const auto resource = FindResource(module, MAKEINTRESOURCE(resource_id), RT_RCDATA);

		if (!resource)
		{
			return nullptr;
		}

		const auto handle = LoadResource(module, resource);
		if (!handle)
		{
			return nullptr;
		}

		void* data = LockResource(handle);
		const auto size = SizeofResource(module, resource);
		if (!data || size == 0)
		{
			return nullptr;
		}

		ImFontConfig config{};
		config.FontDataOwnedByAtlas = false;

		auto* font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
			data,
			static_cast<int>(size),
			base_size,
			&config);

		if (font)
		{
			merge_fallback_fonts(base_size);
		}

		loaded[static_cast<size_t>(type)] = font;
		return font;
	}

	ImFont* get(const font_type type)
	{
		auto* font = loaded[static_cast<size_t>(type)];
		return font ? font : ImGui::GetFont();
	}

	void init()
	{
		auto* regular = load(font_type::regular, IDR_FONT_INTER, 18.0f);
		load(font_type::bold, IDR_FONT_INTER_BOLD, 25.0f);
		load(font_type::black, IDR_FONT_INTER_BLACK, 18.0f);

		if (regular)
		{
			ImGui::GetIO().FontDefault = regular;
		}
	}
}
