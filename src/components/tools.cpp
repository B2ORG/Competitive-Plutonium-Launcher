#include <std_include.hpp>

#include "ui/overlay.hpp"
#include "tools.hpp"

#include <utils/b2.hpp>
#include <utils/crc32.hpp>
#include <utils/http.hpp>
#include <utils/plutonium.hpp>

namespace tools
{
	namespace
	{
		const std::vector<tool> registered_tools
		{
			// waw
			{
				"t4", "WAW Community Patch",
				"0xCE09B2AF",
				"storage\\t4\\raw\\scripts\\sp\\waw-community-patch.gsc",
				"Mandatory for every category",
				true
			},

			// bo1
			{
				"t5", "Competitive T5 Plugin",
				"0x171C983A",
				"plugins\\ct5.dll",
				"Quality of life plugin that offers in-game timers & more",
				false
			},

			// bo2
			{
				"t6", "B2OP",
				"0x012C7252",
				"storage\\t6\\raw\\scripts\\zm\\b2op-plutonium.gsc",
				"Mandatory for all High Round related categories",
				true
			},
			{
				"t6", "B2FR (HUD)",
				"0x719331B2",
				"storage\\t6\\raw\\scripts\\zm\\b2fr_hud.gsc",
				"Mandatory for First Rooms",
				true
			},
			{
				"t6", "B2FR (No HUD)",
				"0x2EDFFA96",
				"storage\\t6\\raw\\scripts\\zm\\b2fr_nohud.gsc",
				"Mandatory for First Rooms",
				true
			},

			{
				"t6", "T6-EE-Timer",
				"0x8C524A1B",
				"storage\\t6\\raw\\scripts\\zm\\t6ee.gsc",
				"Easter Egg Speedrunning timer script",
				false
			},
			{
				"t6", "B2SONG",
				"0xEDA4CEC2",
				"storage\\t6\\raw\\scripts\\zm\\b2song.gsc",
				"Song Speedrunning timer script",
				false
			},
		};

		constexpr auto remote_refresh_interval = std::chrono::minutes(10);
		constexpr auto remote_retry_delay = std::chrono::seconds(30);

		std::mutex download_mutex;
		std::mutex files_mutex;

		std::mutex remote_mutex;
		std::unordered_map<std::string, utils::b2::check_result> remote_cache;
		std::chrono::steady_clock::time_point last_remote_success{};
		std::chrono::steady_clock::time_point last_remote_failure{};
		std::atomic_bool remote_in_flight{ false };

		std::unordered_map<std::string, local_checksum> local_cache;

		std::string get_checksum(const std::filesystem::path& path)
		{
			const auto crc = utils::crc32::from_file(path);
			return crc ? utils::crc32::to_readable_string(*crc) : std::string{};
		}

		std::string get_cached_checksum(const std::filesystem::path& path)
		{
			std::error_code ec;
			const auto modified = std::filesystem::last_write_time(path, ec);
			if (ec)
			{
				return {};
			}

			const auto size = std::filesystem::file_size(path, ec);
			if (ec)
			{
				return {};
			}

			auto& entry = local_cache[path.string()];
			if (entry.hash.empty() || entry.modified != modified || entry.size != size)
			{
				entry = { modified, size, get_checksum(path) };
			}

			return entry.hash;
		}

		void gather_locals(const std::string& game_id, std::vector<local_tool>& locals,
			std::vector<std::string>& wanted)
		{
			const auto appdata = utils::plutonium::get_appdata_path();

			for (const auto& tool : registered_tools)
			{
				if (tool.game_id != game_id)
				{
					continue;
				}

				const auto path = appdata / tool.install_path;
				const bool installed = utils::io::file_exists(path);

				std::string hash;
				if (installed)
				{
					hash = utils::b2::normalize_hash(get_cached_checksum(path));
				}

				// if it's installed what's on disk is what b2 needs to judge, not our baseline
				wanted.push_back(utils::b2::normalize_hash(tool.hash));
				if (!hash.empty())
				{
					wanted.push_back(hash);
				}

				locals.push_back({ &tool, installed, std::move(hash) });
			}
		}

		std::vector<std::string> make_request(const std::vector<std::string>& wanted)
		{
			std::vector<std::string> to_send;

			// what gets us the latest file
			for (const auto& tool : registered_tools)
			{
				to_send.push_back(utils::b2::normalize_hash(tool.hash));
			}

			to_send.insert(to_send.end(), wanted.begin(), wanted.end());

			std::ranges::sort(to_send);
			const auto duplicates = std::ranges::unique(to_send);
			to_send.erase(duplicates.begin(), duplicates.end());

			return to_send;
		}

		void store_remote(const std::vector<std::string>& hashes)
		{
			const auto results = utils::b2::check(hashes);

			const std::lock_guard lock(remote_mutex);

			for (const auto& hash : hashes)
			{
				const auto it = results.find(hash);
				remote_cache[hash] = it != results.end() ? it->second : utils::b2::check_result{};
			}

			last_remote_success = std::chrono::steady_clock::now();
		}

		void fetch_remote(std::vector<std::string> hashes)
		{
			try
			{
				store_remote(hashes);
			}
			catch ([[maybe_unused]] const std::exception& e)
			{
				{
					const std::lock_guard lock(remote_mutex);
					last_remote_failure = std::chrono::steady_clock::now();
				}

			#ifdef DEBUG
				printf("Could not check b2 for tool updates: %s\n", e.what());
			#endif
			}

			remote_in_flight = false;
		}

		void request_remote_refresh(const std::vector<std::string>& wanted)
		{
			if (remote_in_flight.exchange(true))
			{
				return;
			}

			bool blocking = false;

			{
				const std::lock_guard lock(remote_mutex);
				const auto now = std::chrono::steady_clock::now();

				const bool missing = std::ranges::any_of(wanted, [](const std::string& hash)
				{
					return !remote_cache.contains(hash);
				});

				const bool stale = last_remote_success == std::chrono::steady_clock::time_point{} ||
					now - last_remote_success >= remote_refresh_interval;

				const bool cooling_down = last_remote_failure != std::chrono::steady_clock::time_point{} &&
					now - last_remote_failure < remote_retry_delay;

				if ((!missing && !stale) || cooling_down)
				{
					remote_in_flight = false;
					return;
				}

				blocking = missing;
			}

			auto to_send = make_request(wanted);

			if (blocking)
			{
				// captured by copy so to_send is still ours if run_task refuses
				const auto started = overlay::run_task("CHECKING FOR UPDATES",
					[to_send](const overlay::progress& progress)
				{
					progress("Getting tool metadata...", -1.0f);
					fetch_remote(to_send);
				});

				if (started)
				{
					return;
				}
			}

			std::thread(fetch_remote, std::move(to_send)).detach();
		}

		std::optional<utils::b2::check_result> get_check(const std::string& hash)
		{
			const std::lock_guard lock(remote_mutex);

			const auto it = remote_cache.find(hash);
			if (it == remote_cache.end())
			{
				return std::nullopt;
			}

			return it->second;
		}

		// the latest file for this tool, always looked up through its baseline hash
		std::optional<remote_info> get_latest(const tool& tool)
		{
			const auto check = get_check(utils::b2::normalize_hash(tool.hash));
			if (!check)
			{
				return std::nullopt;
			}

			const auto* latest = check->latest();
			if (!latest || latest->checksum.empty() || latest->download_url.empty())
			{
				return std::nullopt;
			}

			return remote_info{
				latest->checksum,
				latest->version,
				latest->download_url,
				check->new_file.has_value()
			};
		}

		void install(const tool& tool, const remote_info& remote, const overlay::progress& progress)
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

			utils::http::download_file(remote.download_url, temp,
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
			if (!utils::b2::verify_file(temp, remote.checksum))
			{
				std::filesystem::remove(temp, ec);
				throw std::runtime_error("Downloaded file failed hash verification");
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

			std::filesystem::remove(backup, ec);

			// t6 specific rule: no patches can mix, they are exclusive to one another
			if (tool.game_id == "t6")
			{
				for (const auto& other : registered_tools)
				{
					if (other.game_id != tool.game_id ||
						other.install_path == tool.install_path)
					{
						continue;
					}

					const auto other_path = appdata / other.install_path;

					ec.clear();
					std::filesystem::remove(other_path, ec);
				}
			}
		}
	}

	std::vector<tool_info> get_tools(const std::string& game_id)
	{
		const std::lock_guard files_lock(files_mutex);

		std::vector<local_tool> locals;
		std::vector<std::string> wanted;
		gather_locals(game_id, locals, wanted);

		request_remote_refresh(wanted);

		std::vector<tool_info> result;

		for (const auto& local : locals)
		{
			const auto latest = get_latest(*local.def);

			// we need the baseline answer, and if the file is on disk, b2's answer about that exact hash
			const bool missing_data = !latest ||
				(local.installed && !local.hash.empty() && !get_check(local.hash));

			// only while a request is actually running, so being offline doesn't load forever
			if (missing_data && remote_in_flight)
			{
				result.push_back({ local.def, state::loading, {}, local.installed });
				continue;
			}

			// doesn't show up if unavailable, default to it
			auto status = state::unavailable;
			auto installed = local.installed;
			std::string version = latest ? latest->version : std::string{};

			if (!local.installed)
			{
				if (latest)
				{
					status = state::ready;
				}
			}
			else if (!latest || local.hash.empty())
			{
				// b2 hasn't answered (offline) or the file is unreadable, can't tell
				status = state::ready;
			}
			else if (local.hash == utils::b2::normalize_hash(latest->checksum))
			{
				status = state::ready;
			}
			else if (const auto check = get_check(local.hash); !check)
			{
				// we haven't asked b2 about this file yet
				status = state::ready;
			}
			else if (check->new_file)
			{
				status = state::update_available;
			}
			else if (check->old_file)
			{
				status = state::ready;
			}
			else
			{
				// b2 doesn't know this file (modified or custom), treat it as not installed so a download is offered
				status = state::repair_available;
			}

			result.push_back({
				local.def,
				status,
				std::move(version),
				installed
			});
		}

		return result;
	}

	void uninstall(const tool& tool)
	{
		const auto& appdata = utils::plutonium::get_appdata_path();
		const auto& path = appdata / tool.install_path;

		if (utils::io::file_exists(path))
		{
			utils::io::remove_file(path);
		}
	}

	void download(const tool& tool)
	{
		const auto remote = get_latest(tool);
		if (!remote)
		{
			return;
		}

		overlay::run_task(
			std::format("DOWNLOADING {}", utils::string::to_upper(tool.name)),
			[&tool, remote = *remote](const overlay::progress& progress)
		{
			try
			{
				install(tool, remote, progress);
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
		});
	}

	void update_installed(const std::string& game_id, const overlay::progress& progress)
	{
		progress("Checking tools...", -1.0f);

		// always ask b2 fresh on launch, the cache could be up to 10 minutes old
		{
			std::vector<local_tool> locals;
			std::vector<std::string> wanted;

			{
				const std::lock_guard files_lock(files_mutex);
				gather_locals(game_id, locals, wanted);
			}

			try
			{
				store_remote(make_request(wanted));
			}
			catch (...)
			{
				return; // couldn't reach b2, launch with what we have
			}
		}

		for (const auto& info : get_tools(game_id))
		{
			if (progress.cancelled())
			{
				return;
			}

			// repair is left alone on purpose, it may be a custom or modified file
			if (!info.installed || info.status != state::update_available)
			{
				continue;
			}

			const auto remote = get_latest(*info.def);
			if (!remote)
			{
				continue;
			}

			try
			{
				install(*info.def, *remote, progress);
			}
			catch ([[maybe_unused]] const std::exception& e)
			{
			#ifdef DEBUG
				printf("Could not update %s: %s\n", info.def->name.c_str(), e.what());
			#endif
			}
		}
	}
}
