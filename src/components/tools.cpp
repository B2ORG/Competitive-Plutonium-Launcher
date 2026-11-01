
#include <std_include.hpp>

#include "tools.hpp"
#include "ui/overlay.hpp"

#include <utils/http.hpp>
#include <utils/plutonium.hpp>

namespace tools
{
	namespace
	{
		const std::vector<tool> registered_tools
		{
			{
				"t4", "WaW Community Patch",
				"0xCE09B2AF",
				"storage\\t4\\raw\\scripts\\sp\\waw-community-patch.gsc",
				"https://gitlab.com/-/project/69300023/uploads/3ea0298c3d2a9327a13b219a1f1a19b5/waw-community-patch.gsc",
				"every category"
			},

			{
				"t6", "B2OP",
				"0x012C7252",
				"storage\\t6\\raw\\scripts\\zm\\b2op-plutonium.gsc",
				"https://github.com/B2ORG/T6-B2OP-PATCH/releases/download/v4.12/b2op-plutonium.gsc",
				"all High Round related categories"
			},
			{
				"t6", "B2FR (HUD)",
				"0x719331B2",
				"storage\\t6\\raw\\scripts\\zm\\b2fr_hud.gsc",
				"https://github.com/B2ORG/T6-B2FR-PATCH/releases/download/v3.9/b2fr_hud.gsc",
				"First Rooms"
			},
			{
				"t6", "B2FR (No HUD)",
				"0x2EDFFA96",
				"storage\\t6\\raw\\scripts\\zm\\b2fr_nohud.gsc",
				"https://github.com/B2ORG/T6-B2FR-PATCH/releases/download/v3.9/b2fr_nohud.gsc",
				"First Rooms"
			}
		};

		std::mutex download_mutex;
		std::mutex files_mutex;

		// crc32, move this to its own func at some point
		std::string get_checksum(const std::filesystem::path& path)
		{
			std::ifstream file(path, std::ios::binary);

			if (!file)
			{
				return {};
			}

			auto crc = 0xFFFFFFFFu;
			std::array<char, 4096> buffer{};

			while (file.read(buffer.data(), buffer.size()) || file.gcount())
			{
				for (std::streamsize i = 0; i < file.gcount(); ++i)
				{
					crc ^= static_cast<unsigned char>(buffer[i]);

					for (auto bit = 0; bit < 8; ++bit)
					{
						crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
					}
				}
			}

			if (file.bad())
			{
				return {};
			}

			crc ^= 0xFFFFFFFFu;
			file.close();

			return std::format("0x{:08X}", crc);
		}

		bool is_tool_installed(const tool& tool)
		{
			const auto path = utils::plutonium::get_appdata_path() / tool.install_path;

			if (!utils::io::file_exists(path))
			{
				return false;
			}

			return get_checksum(path) == tool.hash;
		}

		void install(const tool& tool, const overlay::progress& progress)
		{
			const std::lock_guard download_lock(download_mutex);

			const auto appdata = utils::plutonium::get_appdata_path();
			const auto destination = appdata / tool.install_path;

			auto temp = destination;
			temp += ".download";

			auto backup = destination;
			backup += ".backup";

			// it should already exist, but for first time users it may not
			std::filesystem::create_directories(destination.parent_path());

			std::error_code ec;
			std::filesystem::remove(temp, ec);

			const auto status = std::format("Downloading {}...", tool.name);

			utils::http::download_file(tool.download_url, temp,
				[&](const size_t now, const size_t total)
				{
					return progress(
						status,
						total ? static_cast<float>(now) / static_cast<float>(total) : -1.0f
					);
				});

			if (progress.cancelled())
			{
				std::filesystem::remove(temp, ec);
				return;
			}

			// it WILL invalidate a game if the hash is not exactly what it is supposed to be
			const auto checksum = get_checksum(temp);
			if (checksum != tool.hash)
			{
				std::filesystem::remove(temp, ec);
				throw std::runtime_error("Downloaded file failed CRC32 verification");
			}

			const std::lock_guard files_lock(files_mutex);
			const bool had_existing_file = utils::io::file_exists(destination);

			std::filesystem::remove(backup, ec);
			ec.clear();

			// already had it
			if (had_existing_file)
			{
				std::filesystem::rename(destination, backup);
			}

			try
			{
				std::filesystem::rename(temp, destination);
			}
			catch (...)
			{
				if (had_existing_file)
				{
					std::filesystem::rename(backup, destination, ec);
				}

				throw; // this works?
			}

			// t6 specific rule: no patches can mix, and no other custom patches, they are exclusive to one another
			if (tool.game_id == "t6")
			{
				for (const auto& existing : registered_tools)
				{
					if (existing.game_id != tool.game_id ||
						existing.install_path == tool.install_path)
					{
						continue;
					}

					ec.clear();
				}
			}

			std::filesystem::remove(backup, ec);
		}
	}

	std::vector<tool_info> get_tools(const std::string& game_id)
	{
		const std::lock_guard files_lock(files_mutex);

		const auto appdata = utils::plutonium::get_appdata_path();
		std::vector<tool_info> result;

		for (const auto& tool : registered_tools)
		{
			if (tool.game_id != game_id)
			{
				continue;
			}

			const auto path = appdata / tool.install_path;
			const bool installed = utils::io::file_exists(path);
			const bool up_to_date = installed && is_tool_installed(tool);
			const bool available = !tool.download_url.empty();

			// doesn't show up if unavailable, default to it
			auto status = state::unavailable;

			if (!installed && available)
			{
				status = state::ready;
			}
			else if (installed && up_to_date)
			{
				status = state::ready;
			}
			else if (installed && available)
			{
				status = state::update_available;
			}

			result.push_back({
				&tool,
				status,
				{},
				installed
			});
		}

		return result;
	}

	void download(const tool& tool)
	{
		if (tool.download_url.empty())
		{
			return;
		}

		overlay::run_task(
			std::format("DOWNLOADING {}", utils::string::to_upper(tool.name)),
			[&tool](const overlay::progress& progress)
			{
				try
				{
					install(tool, progress);
				}
				catch (const std::exception& e)
				{
					if (progress.cancelled())
					{
						return;
					}

				#ifdef DEBUG
					printf("Could not download %s: %s\n", tool.name.c_str(), e.what());
				#endif

					progress(std::format("Download failed: {}", e.what()), 0.0f);
					progress.wait(5.0f);
				}
			}
		);
	}
}
