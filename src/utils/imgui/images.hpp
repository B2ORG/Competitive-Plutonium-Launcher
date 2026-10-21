#pragma once

namespace images
{
	struct texture_t
	{
		ImTextureID id{};
		int width = 0;
		int height = 0;

		explicit operator bool() const
		{
			return id != ImTextureID{};
		}
	};

	const texture_t& get(int resource_id, int height);
	void release_all();
}
