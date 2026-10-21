#include <std_include.hpp>

#include "fonts.hpp"
#include "resource.hpp"

namespace fonts
{
	std::array<ImFont*, static_cast<size_t>(font_type::count)> loaded{};

	ImFont* load(const font_type type, const int resource_id, const float base_size)
	{
		const auto module = GetModuleHandleW(nullptr);
		const auto resource = FindResource(module, MAKEINTRESOURCE(resource_id), RT_RCDATA);

		if (!resource)
		{
			printf("failed to set resource var for %i\n", resource_id);
			return nullptr;
		}

		const auto handle = LoadResource(module, resource);
		if (!handle)
		{
			printf("failed to set handle var for %i\n", resource_id);
			return nullptr;
		}

		void* data = LockResource(handle);
		const auto size = SizeofResource(module, resource);
		if (!data || size == 0)
		{
			printf("data for %i was bad\n", resource_id);
			return nullptr;
		}

		ImFontConfig config{};
		config.FontDataOwnedByAtlas = false;

		auto* font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
			data,
			static_cast<int>(size),
			base_size,
			&config);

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
