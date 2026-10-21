#pragma once

namespace fonts
{
	enum class font_type
	{
		regular,
		bold,
		black,
		count
	};

	ImFont* load(const font_type type, const int resource_id, const float base_size);
	ImFont* get(const font_type type);
	void init();
}
