#include <std_include.hpp>

#include "ui/overlay.hpp"
#include "tools.hpp"

#include <utils/b2.hpp>
#include <utils/zip.hpp>
#include <utils/http.hpp>
#include <utils/crc32.hpp>
#include <utils/plutonium.hpp>

namespace tools
{
	namespace
	{
		const std::vector<tool> registered_tools
		{
			// t4
			{
				.id = "t4_patch",
				.game_id = "t4",
				.name = "WAW Community Patch",
				.hash = "0xCE09B2AF",
				.install_path = "storage\\t4\\raw\\scripts\\sp\\waw-community-patch.gsc",
				.description = "Mandatory for every category",
				.mandatory = true
			},

			// t5
			{
				.id = "t5_ct5",
				.game_id = "t5",
				.name = "Competitive T5 Plugin",
				.hash = "0x171C983A",
				.install_path = "plugins\\ct5.dll",
				.description = "Quality of life plugin that offers in-game timers & more",
				.mandatory = false
			},
			{
				.id = "t5_strat_tester",
				.game_id = "t5",
				.name = "BO1-StratTester",
				.hash = "0xCCEDD012",
				.install_path = "storage\\t5\\StratTester.zip",
				.description = "Strat testing mod by 5and5",
				.mandatory = false,
				.extract_path = "storage\\t5\\mods"
			},

			// t6 hrs
			{
				.id = "t6_b2op",
				.game_id = "t6",
				.name = "B2OP",
				.hash = "0x012C7252",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2op-plutonium.gsc",
				.description = "Mandatory for all High Round related categories",
				.mandatory = true,
				.group = "t6_scripts"
			},
			{
				.id = "t6_b2fr_hud",
				.game_id = "t6",
				.name = "B2FR (HUD)",
				.hash = "0x719331B2",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2fr_hud.gsc",
				.description = "Mandatory for First Rooms",
				.mandatory = true,
				.group = "t6_scripts"
			},
			{
				.id = "t6_b2fr_nohud",
				.game_id = "t6",
				.name = "B2FR (No HUD)",
				.hash = "0x2EDFFA96",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2fr_nohud.gsc",
				.description = "Mandatory for First Rooms",
				.mandatory = true,
				.group = "t6_scripts"
			},

			// t6 ees
			{
				.id = "t6_ee_timer",
				.game_id = "t6",
				.name = "T6-EE-Timer",
				.hash = "0x8C524A1B",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\t6ee.gsc",
				.description = "Easter Egg Speedrunning timer script",
				.mandatory = false,
				.group = "t6_scripts"
			},
			{
				.id = "t6_ee_plugin",
				.game_id = "t6",
				.name = "T6-EE-Timer Plugin",
				.hash = "0xF0CF6860",
				.install_path = "plugins\\T6EE_Plugin.dll",
				.description = "Optional timer script plugin for LiveSplit integration",
				.mandatory = false,
				.group = "t6_scripts",
				.compatible_with = { "t6_ee_timer" }
			},

			// t6 songs
			{
				.id = "t6_b2song",
				.game_id = "t6",
				.name = "B2SONG",
				.hash = "0xEDA4CEC2",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2song.gsc",
				.description = "Song Speedrunning timer script",
				.mandatory = false,
				.group = "t6_scripts"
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

		bool is_plugin(const tool& tool)
		{
			return !tool.install_path.empty() &&
				*tool.install_path.begin() == "plugins";
		}

		bool is_archive(const tool& tool)
		{
			return !tool.extract_path.empty();
		}

		bool conflicts(const tool& a, const tool& b)
		{
			if (&a == &b)
			{
				return false;
			}

			// only one plugin at a time
			if (is_plugin(a) && is_plugin(b))
			{
				return true;
			}

			if (a.game_id != b.game_id || a.group.empty() || a.group != b.group)
			{
				return false;
			}

			const auto lists = [](const tool& x, const tool& y)
			{
				return std::ranges::find(x.compatible_with, y.id) != x.compatible_with.end();
			};

			return !lists(a, b) && !lists(b, a);
		}

		std::filesystem::path get_manifest_path(const tool& tool)
		{
			auto path = utils::plutonium::get_appdata_path() / tool.install_path;
			path += ".manifest";
			return path;
		}

		// never trust the manifest to stay inside the extract folder
		bool is_safe_relative(const std::filesystem::path& path)
		{
			if (path.empty() || path.is_absolute() || path.has_root_name())
			{
				return false;
			}

			return std::ranges::none_of(path, [](const std::filesystem::path& part)
			{
				return part == "..";
			});
		}

		std::vector<std::filesystem::path> list_files(const std::filesystem::path& root)
		{
			std::vector<std::filesystem::path> files;

			std::error_code ec;
			for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
			{
				if (it->is_regular_file(ec))
				{
					files.push_back(std::filesystem::relative(it->path(), root));
				}
			}

			return files;
		}

		void write_manifest(const tool& tool, const std::vector<std::filesystem::path>& files)
		{
			std::ofstream out(get_manifest_path(tool), std::ios::trunc);

			for (const auto& file : files)
			{
				out << file.generic_string() << '\n';
			}
		}

		std::vector<std::filesystem::path> read_manifest(const tool& tool)
		{
			std::vector<std::filesystem::path> files;

			std::ifstream in(get_manifest_path(tool));
			std::string line;

			while (std::getline(in, line))
			{
				if (!line.empty() && line.back() == '\r')
				{
					line.pop_back();
				}

				const std::filesystem::path path(line);
				if (is_safe_relative(path))
				{
					files.push_back(path);
				}
			}

			return files;
		}

		void remove_extracted(const tool& tool)
		{
			const auto root = utils::plutonium::get_appdata_path() / tool.extract_path;

			std::error_code ec;
			for (const auto& rel : read_manifest(tool))
			{
				const auto file = root / rel;
				std::filesystem::remove(file, ec);

				for (auto dir = file.parent_path(); dir != root && dir.has_relative_path(); dir = dir.parent_path())
				{
					ec.clear();
					if (!std::filesystem::remove(dir, ec) || ec)
					{
						break;
					}
				}
			}

			ec.clear();
			std::filesystem::remove(get_manifest_path(tool), ec);
		}

		void merge_directory(const std::filesystem::path& staging, const std::filesystem::path& target,
			const std::vector<std::filesystem::path>& files)
		{
			for (const auto& rel : files)
			{
				const auto source = staging / rel;
				const auto destination = target / rel;

				std::filesystem::create_directories(destination.parent_path());

				std::error_code ec;
				std::filesystem::remove(destination, ec);

				ec.clear();
				std::filesystem::rename(source, destination, ec);

				if (ec)
				{
					std::filesystem::copy_file(source, destination, std::filesystem::copy_options::overwrite_existing);
				}
			}

			std::error_code ec;
			std::filesystem::remove_all(staging, ec);
		}

		bool is_installed(const tool& tool)
		{
			const auto appdata = utils::plutonium::get_appdata_path();

			if (!utils::io::file_exists(appdata / tool.install_path))
			{
				return false;
			}

			return !is_archive(tool) || utils::io::file_exists(get_manifest_path(tool));
		}

		// no locking, callers decide
		void remove_tool(const tool& tool)
		{
			const auto appdata = utils::plutonium::get_appdata_path();

			if (is_archive(tool))
			{
				remove_extracted(tool);
			}

			std::error_code ec;
			std::filesystem::remove(appdata / tool.install_path, ec);
		}

		void remove_conflicts(const tool& installed)
		{
			for (const auto& other : registered_tools)
			{
				if (conflicts(installed, other))
				{
					remove_tool(other);
				}
			}
		}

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
				const bool installed = is_installed(tool);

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
			if (wanted.empty())
			{
				return;
			}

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

		std::filesystem::path extract_to_staging(const tool& tool, const std::filesystem::path& zip,
			const overlay::progress& progress)
		{
			auto staging = utils::plutonium::get_appdata_path() / tool.extract_path;
			staging += ".extract";

			std::error_code ec;
			std::filesystem::remove_all(staging, ec);
			std::filesystem::create_directories(staging);

			try
			{
				const auto status = std::format("Extracting {}...", tool.name);
				utils::zip::extract(zip, staging, [&](const size_t now, const size_t total)
				{
					return progress(status, total ? static_cast<float>(now) / static_cast<float>(total) : -1.0f);
				});
			}
			catch (...)
			{
				std::filesystem::remove_all(staging, ec);
				throw;
			}

			return staging;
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

			// zips are extracted before anything on disk is touched, so a bad zip leaves the current install alone
			std::filesystem::path staging;
			std::vector<std::filesystem::path> extracted;
			if (is_archive(tool))
			{
				try
				{
					staging = extract_to_staging(tool, temp, progress);
					extracted = list_files(staging);
				}
				catch (...)
				{
					std::filesystem::remove_all(staging, ec);
					std::filesystem::remove(temp, ec);
					throw;
				}

				if (progress.cancelled())
				{
					std::filesystem::remove_all(staging, ec);
					std::filesystem::remove(temp, ec);
					return;
				}
			}

			const std::lock_guard files_lock(files_mutex);

			// folder first: if the zip swap below fails the hash still mismatches and the update is offered again
			if (is_archive(tool))
			{
				try
				{
					remove_extracted(tool);
					merge_directory(staging, appdata / tool.extract_path, extracted);
					write_manifest(tool, extracted);
				}
				catch (...)
				{
					std::filesystem::remove_all(staging, ec);
					std::filesystem::remove(temp, ec);
					throw;
				}
			}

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

			remove_conflicts(tool);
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
		const std::lock_guard files_lock(files_mutex);
		remove_tool(tool);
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

			if (!wanted.empty())
			{
				try
				{
					store_remote(make_request(wanted));
				}
				catch (...)
				{
					return; // couldn't reach b2, launch with what we have
				}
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
