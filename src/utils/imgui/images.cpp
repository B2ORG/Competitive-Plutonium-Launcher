#include <std_include.hpp>

#include "images.hpp"
#include "components/window.hpp"

#include <utils/image.hpp>

namespace images
{
	namespace
	{
		std::map<std::pair<int, int>, texture_t> cache{};
		std::vector<LPDIRECT3DTEXTURE9> textures{};

		std::string read_resource(int resource_id)
		{
			const auto module = GetModuleHandleW(nullptr);
			const auto resource = FindResource(module, MAKEINTRESOURCE(resource_id), RT_RCDATA);
			if (!resource)
			{
				return {};
			}

			const auto loaded = LoadResource(module, resource);
			if (!loaded)
			{
				return {};
			}

			const auto data = LockResource(loaded);
			const auto size = SizeofResource(module, resource);
			if (!data || size == 0)
			{
				return {};
			}

			return std::string(static_cast<const char*>(data), size);
		}

		uint8_t to_byte(double value)
		{
			return static_cast<uint8_t>(std::clamp(value + 0.5, 0.0, 255.0));
		}

		std::vector<uint8_t> resample(const uint8_t* src, UINT sw, UINT sh, UINT dw, UINT dh)
		{
			const double x_scale = static_cast<double>(sw) / dw;
			const double y_scale = static_cast<double>(sh) / dh;

			std::vector<float> tmp(static_cast<size_t>(dw) * sh * 4);

			for (UINT y = 0; y < sh; ++y)
			{
				const auto* row = src + static_cast<size_t>(y) * sw * 4;

				for (UINT x = 0; x < dw; ++x)
				{
					const double x0 = x * x_scale;
					const double x1 = x0 + x_scale;
					const UINT last = std::min(static_cast<UINT>(std::ceil(x1)), sw);

					double acc[4]{};
					for (UINT s = static_cast<UINT>(x0); s < last; ++s)
					{
						const double weight = std::min(s + 1.0, x1) - std::max(static_cast<double>(s), x0);
						const double a = row[s * 4 + 3] / 255.0;

						acc[0] += row[s * 4 + 0] * a * weight;
						acc[1] += row[s * 4 + 1] * a * weight;
						acc[2] += row[s * 4 + 2] * a * weight;
						acc[3] += row[s * 4 + 3] * weight;
					}

					auto* out = &tmp[(static_cast<size_t>(y) * dw + x) * 4];
					for (size_t i = 0; i < 4; ++i)
					{
						out[i] = static_cast<float>(acc[i] / x_scale);
					}
				}
			}

			std::vector<uint8_t> dst(static_cast<size_t>(dw) * dh * 4);

			for (UINT y = 0; y < dh; ++y)
			{
				const double y0 = y * y_scale;
				const double y1 = y0 + y_scale;
				const UINT last = std::min(static_cast<UINT>(std::ceil(y1)), sh);

				for (UINT x = 0; x < dw; ++x)
				{
					double acc[4]{};
					for (UINT s = static_cast<UINT>(y0); s < last; ++s)
					{
						const double weight = std::min(s + 1.0, y1) - std::max(static_cast<double>(s), y0);
						const auto* p = &tmp[(static_cast<size_t>(s) * dw + x) * 4];

						for (size_t i = 0; i < 4; ++i)
						{
							acc[i] += p[i] * weight;
						}
					}

					for (auto& v : acc)
					{
						v /= y_scale;
					}

					auto* out = &dst[(static_cast<size_t>(y) * dw + x) * 4];
					const double alpha = acc[3];
					if (alpha > 0.0)
					{
						const double unpremultiply = 255.0 / alpha;
						out[0] = to_byte(acc[2] * unpremultiply); // B
						out[1] = to_byte(acc[1] * unpremultiply); // G
						out[2] = to_byte(acc[0] * unpremultiply); // R
					}
					out[3] = to_byte(alpha);
				}
			}

			return dst;
		}

		LPDIRECT3DTEXTURE9 upload(const std::vector<uint8_t>& bgra, UINT w, UINT h)
		{
			auto* device = window::device;
			if (!device)
			{
				return nullptr;
			}

			LPDIRECT3DTEXTURE9 tex{};
			if (FAILED(device->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)))
			{
				return nullptr;
			}

			D3DLOCKED_RECT locked{};
			if (FAILED(tex->LockRect(0, &locked, nullptr, 0)))
			{
				tex->Release();
				return nullptr;
			}

			for (UINT y = 0; y < h; ++y)
			{
				memcpy(static_cast<uint8_t*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch,
					bgra.data() + static_cast<size_t>(y) * w * 4, static_cast<size_t>(w) * 4);
			}

			tex->UnlockRect(0);
			return tex;
		}

		// target_height 0 keeps the image's original size
		texture_t load(int resource_id, int target_height)
		{
			const auto file = read_resource(resource_id);
			if (file.empty())
			{
				return {};
			}

			utils::image::image img{};
			try
			{
				img = utils::image::load_image(file);
			}
			catch (...)
			{
				return {};
			}

			const auto sw = static_cast<UINT>(img.width);
			const auto sh = static_cast<UINT>(img.height);

			UINT dw = sw;
			UINT dh = sh;
			if (target_height > 0)
			{
				dh = static_cast<UINT>(target_height);
				dw = std::max(1u, static_cast<UINT>(std::lround(static_cast<double>(sw) * dh / sh)));
			}

			const auto pixels = resample(reinterpret_cast<const uint8_t*>(img.data.data()), sw, sh, dw, dh);
			auto* tex = upload(pixels, dw, dh);
			if (!tex)
			{
				return {};
			}

			textures.push_back(tex);

			return { (ImTextureID)(intptr_t)tex, static_cast<int>(dw), static_cast<int>(dh) };
		}
	}

	const texture_t& get(int resource_id, int height)
	{
		const auto key = std::make_pair(resource_id, height);

		const auto it = cache.find(key);
		if (it != cache.end())
		{
			return it->second;
		}

		return cache.emplace(key, load(resource_id, height)).first->second;
	}

	void release_all()
	{
		for (auto* tex : textures)
		{
			tex->Release();
		}

		textures.clear();
		cache.clear();
	}
}
