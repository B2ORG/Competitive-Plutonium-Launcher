#include <std_include.hpp>

#ifdef CPL_MANIFEST_TOOLS
#include "tools.hpp"
#include "manifest_install.hpp"
#include "quarantine.hpp"
#include "profiles.hpp"
#include "updater.hpp"
#include <utils/http.hpp>
#include <utils/manifest_archive.hpp>
#include <utils/finally.hpp>
#include <condition_variable>
#include <deque>
#include <set>
#include <thread>
#include <utils/plutonium.hpp>
#include <future>
#include <tuple>

namespace tools
{
	namespace
	{
		namespace fs = std::filesystem;
		namespace manifest = utils::tool_manifest;
		using clock = std::chrono::steady_clock;
		using manifest::script_tree;
		using project_ptr = std::shared_ptr<const tool>;
		const std::string endpoint = "https://b2.wtf/api/gsc/v2/launcher";

		struct package_asset
		{
			std::string folder, name, sha256;
			JS_OBJ(folder, name, sha256);
		};

		struct cached_definition
		{
			std::string game, selection, project;
			std::vector<package_asset> assets;
			JS_OBJ(game, selection, project, assets);
		};

		struct replacement
		{
			std::string game, from, to;
			JS_OBJ(game, from, to);
		};

		struct metadata
		{
			std::vector<cached_definition> definitions;
			std::vector<replacement> replacements;
			// Derived afresh from profile choices. Never serialized.
			std::unordered_set<std::string> configured;
			JS_OBJ(definitions, replacements);
		};

		struct row
		{
			tool_info info;
			std::string selection;
			std::vector<std::string> aliases;
			project_ptr previous;
			std::vector<manifest::file> obsolete, assets;
			bool managed = false; // Selected by a profile using this folder, independent of file presence.
			bool recognized = false;
			std::vector<size_t> pending_files;

			// A recognized loose patch can be upgraded without first adopting
			// it into the profile. Never override another profile's selection.
			bool external_update() const
			{
				return !managed && !info.wanted && recognized && info.outdated() && !info.needs_choice
					&& previous && std::ranges::any_of(previous->own_files(), [](const auto& f)
						{ return f.script(); });
			}

			void add_alias(const std::string& key)
			{
				if (key != selection && !std::ranges::contains(aliases, key)) aliases.push_back(key);
			}

			// A profile may still name the project that preceded a now-merged variant.
			void include_replacements(const std::vector<replacement>& links)
			{
				const auto include = [&](const std::string& key)
				{
					for (const auto& link : links)
					{
						if (link.game == info.def->game_id && link.to == key) add_alias(link.from);
					}
				};
				include(selection);
				for (size_t i = 0; i < aliases.size(); ++i)
				{
					const auto key = aliases[i];
					include(key);
				}
			}

			void collect_removals(const manifest::update& update)
			{
				// Each predecessor authorizes only its own removals and in-place
				// replacements. The installer verifies these files again on disk.
				for (const auto& old : update.installed.files)
				{
					const auto replaced = std::ranges::any_of(info.def->files, [&](const auto& next)
					{
						return manifest::same_path(old.path, next.path);
					});
					if (replaced || std::ranges::any_of(update.remove, [&](const auto& f)
					{
						return manifest::same_path(old.path, f.path) && old.digest() == f.digest();
					}))
					{
						obsolete.push_back(old);
					}
				}
			}
		};

		using digests = manifest_install::file_check;

		// One priority queue for all games in this check. Network waits never
		// occupy a reader, and a late catalog can still put its scripts first.
		class file_readers
		{
			using job = std::packaged_task<digests()>;
			std::mutex mutex_;
			std::condition_variable_any wake_;
			std::deque<job> pending_;
			std::array<std::jthread, 4> workers_;

		public:
			file_readers()
			{
				for (auto& worker : workers_)
				{
					worker = std::jthread([this](std::stop_token stop)
					{
						while (!stop.stop_requested())
						{
							std::unique_lock lock(mutex_);
							if (!wake_.wait(lock, stop, [&] { return !pending_.empty(); })) return;
							auto task = std::move(pending_.front());
							pending_.pop_front();
							lock.unlock();
							task();
						}
					});
				}
			}

			std::future<digests> submit(const fs::path& path, const bool priority, const overlay::progress& progress, const bool protect)
			{
				job task([path, &progress, protect]
				{
					if (progress.cancelled()) return digests{};
					return digests::read(path, protect, &progress);
				});
				auto future = task.get_future();
				{
					const std::lock_guard lock(mutex_);
					if (priority) pending_.push_front(std::move(task));
					else pending_.push_back(std::move(task));
				}
				wake_.notify_one();
				return future;
			}
		};

		struct snapshot
		{
			manifest::catalog projects;
			fs::path root;
			std::optional<fs::file_time_type> metadata_time;
			// Only the current scan's observations. Never persisted or reused on refresh.
			std::map<fs::path, digests, manifest::path_less> observed;
			// Enumerate a package's members at most once per scan, grouped by filename.
			std::map<fs::path, std::map<fs::path, std::vector<fs::path>, manifest::path_less>, manifest::path_less> nested;

			void finish_scan()
			{
				observed.clear();
				nested.clear();
				script_copies.clear();
			}
			manifest::catalog selected;
			// A group may contain only an installed project that is no longer offered.
			std::map<std::string, std::vector<manifest::group>> groups;
			std::vector<row> rows;
			std::map<std::string, localization::entry> messages;
			bool unresolved_plugin = false;
			std::unordered_set<std::string> confirmed;
			std::map<std::string, std::chrono::sys_seconds> refreshed_at;
			std::map<std::string, manifest::checksum_results> script_checks;
			// Indexed by the corresponding raw directory, never used as install targets.
			std::map<fs::path, std::vector<manifest::file>, manifest::path_less> script_copies;
			clock::time_point refresh = clock::now() + 10min;
		};

		// Workers publish complete snapshots. A frame keeps its project objects alive.
		std::atomic<std::shared_ptr<const snapshot>> current;
		std::atomic<bool> queued = false, interrupted = false;
		std::atomic<bool> prefetching = false;

		bool busy()
		{
			return overlay::busy() || overlay::busy(overlay::task_slot::background) || overlay::busy(overlay::task_slot::patches);
		}

		fs::path directory()
		{
			return profiles::data_directory() / "b2-v2";
		}

		fs::path metadata_path(const fs::path& root)
		{
			auto folder = fs::weakly_canonical(root).native();
			std::ranges::transform(folder, folder.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
			const auto key = utils::string::to_utf8(folder);
			return directory() / std::format("catalog-metadata-{:08x}.json", utils::crc32::from_data(key.data(), key.size()));
		}

		// GUI and shortcut processes can apply different profiles to one folder.
		// Changes to archive or migration metadata invalidate package shortcuts.
		std::optional<fs::file_time_type> metadata_time(const fs::path& root)
		{
			std::error_code ec;
			const auto time = fs::last_write_time(metadata_path(root), ec);
			if (ec == std::errc::no_such_file_or_directory) return fs::file_time_type::min();
			if (ec) return {};
			return time;
		}

		metadata read_metadata(const fs::path& path)
		{
			metadata data;
			if (fs::exists(path))
			{
				const auto json = utils::io::read_file(path);
				JS::ParseContext context(json);
				if (context.parseTo(data) != JS::Error::NoError)
				{
					printf("Ignoring invalid catalog metadata: %s\n", utils::io::path_to_utf8(path).c_str());
					return {};
				}
			}
			return data;
		}

		std::vector<std::string>& ids(config::tool_selections& selection, const std::string& game)
		{
			const auto found = std::ranges::find(selection, game, &config::tool_selection::game_id);
			return found == selection.end() ? selection.emplace_back(config::tool_selection{ game, {} }).ids : found->ids;
		}

		// Known v1 install locations for migration and update checks.
		struct legacy_tool
		{
			std::string path, key;
		};

		const std::vector<legacy_tool> legacy_paths{
			{ "storage/t4/raw/scripts/sp/waw-community-patch.gsc", "t4_patch" },
			{ "plugins/ct5.dll", "t5_ct5" },
			{ "storage/t6/raw/scripts/zm/b2op-plutonium.gsc", "t6_b2op" },
			{ "storage/t6/raw/scripts/zm/b2fr_hud.gsc", "t6_b2fr_hud" },
			{ "storage/t6/raw/scripts/zm/b2fr_nohud.gsc", "t6_b2fr_nohud" },
			{ "storage/t6/raw/scripts/zm/t6ee.gsc", "t6_ee_timer" },
			{ "plugins/t6ee_plugin.dll", "t6_ee_plugin" },
			{ "storage/t6/raw/scripts/zm/b2song.gsc", "t6_b2song" }
		};

		auto legacy_match(const tool& project)
		{
			for (const auto& file : project.own_files())
			{
				const auto path = utils::string::to_lower(utils::io::path_to_utf8(file.path, true));
				const auto it = std::ranges::find(legacy_paths, path, &legacy_tool::path);
				if (it != legacy_paths.end() && it->key.starts_with(project.game_id + "_"))
				{
					return it;
				}
			}
			return legacy_paths.end();
		}

		// A new release can combine the old branches into one install, with or
		// without a variant ID. Hiding an option on the same release still asks.
		bool merges_variants(const manifest::catalog& projects, const tool& old, const tool& target)
		{
			return !old.variant_id.empty() && old.version_id != target.version_id
				&& std::ranges::none_of(projects, [&](const auto& other)
				{
					return other->game_id == target.game_id && other->id == target.id
						&& other->variant_id != target.variant_id;
				});
		}

		const tool* legacy_target(const manifest::catalog& projects, const tool& old)
		{
			const auto same = std::ranges::find_if(projects, [&](const auto& p)
			{
				return p->game_id == old.game_id && p->id == old.id;
			});
			if (same != projects.end())
			{
				return old.variant_id != (*same)->variant_id && merges_variants(projects, old, **same)
					? same->get() : nullptr;
			}
			// A retired preview project may now be a public project or one of its variants.
			if (!old.variant_id.empty())
			{
				return nullptr;
			}
			const auto alias = legacy_match(old);
			if (alias == legacy_paths.end())
			{
				return nullptr;
			}
			const tool* candidate = nullptr;
			const tool* exact = nullptr;
			size_t count = 0;
			for (const auto& p : projects)
			{
				if (p->game_id != old.game_id || legacy_match(*p) != alias)
				{
					continue;
				}
				candidate = p.get();
				++count;
				if (std::ranges::any_of(p->own_files(), [&](const auto& f)
				{
					return std::ranges::any_of(old.own_files(), [&](const auto& prior)
					{
						return manifest::same_path(f.path, prior.path) && f.digest() == prior.digest();
					});
				}))
				{
					if (exact)
					{
						return nullptr;
					}
					exact = candidate;
				}
			}
			return count == 1 ? candidate : exact;
		}

		void save_metadata(const fs::path& root, const metadata& data)
		{
			const auto path = metadata_path(root);
			if (data.definitions.empty() && data.replacements.empty() && !fs::exists(path)) return;
			const auto json = JS::serializeStruct(data);
			if (utils::io::read_file(path) == json) return;
			if (!utils::io::write_file_atomically(path, json))
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_inventory_save));
			}
		}

		// Inactive profiles may have a selection but no installed files or catalog cache.
		// Preserve the mapping before overwriting their last catalog with the old IDs.
		void migrate_catalog(const std::string& prior, const std::string& game, const manifest::catalog& items,
			const fs::path& root, metadata& data)
		{
			if (prior.empty())
			{
				return;
			}
			manifest::catalog previous;
			try
			{
				previous = manifest::parse(prior, game);
			}
			catch (const std::exception&)
			{
				return; // A corrupt cache should not block a fresh catalog.
			}
			const auto before = data.replacements.size();
			bool changed = false;
			for (const auto& old : previous)
			{
				// Remember withdrawn definitions, whether or not they were ever
				// installed. Only a fresh digest match can surface a retired row.
				const auto key = old->selection_key();
				if (!old->unavailable && std::ranges::none_of(items, [&](const auto& p)
					{ return p->selection_key() == key; })
					&& std::ranges::none_of(data.definitions, [&](const auto& entry)
					{ return entry.game == game && entry.selection == key; }))
				{
					data.definitions.push_back({ game, key, old->json });
					changed = true;
				}
				const auto* target = legacy_target(items, *old);
				if (!target) continue;
				const auto remember = [&](const std::string& key)
				{
					if (std::ranges::none_of(data.replacements, [&](const replacement& link)
					{
						return link.game == game && link.from == key;
					}))
					{
						data.replacements.push_back({ game, key, target->selection_key() });
					}
				};
				remember(old->selection_key());
				if (!old->variant_id.empty())
				{
					if (const auto alias = legacy_match(*old); alias != legacy_paths.end()) remember(alias->key);
				}
			}
			if (changed || data.replacements.size() != before)
			{
				save_metadata(root, data);
			}
		}

		// Serialized by tool-files.lock. A profile switch usually sees identical files and catalog.
		struct update_response
		{
			std::vector<std::string> hashes;
			std::vector<manifest::observed_file> packages;
			clock::time_point expires;
			std::vector<manifest::update> results;
			bool failed = false;
			std::optional<manifest::checksum_results> script_checks;
		};

		struct cached_check
		{
			std::string catalog;
			fs::path root;
			bool confirmed = false;
			update_response loose;
			std::map<std::string, update_response> packages;
		};
		std::map<std::string, cached_check> checks;

		std::future<std::string> request_catalog(snapshot& view, const std::string& game, const bool online,
			const overlay::progress& progress, const metadata& data, const bool force)
		{
			const auto path = directory() / (game + ".json");
			std::error_code ec;
			const auto modified = fs::last_write_time(path, ec);
			const auto now = fs::file_time_type::clock::now();
			// The catalog file is touched even on an unchanged successful response.
			// Reuse its timestamp on cache hits and when a request fails.
			if (!ec && modified <= now)
				view.refreshed_at[game] = std::chrono::floor<std::chrono::seconds>(
					std::chrono::clock_cast<std::chrono::system_clock>(modified));
			auto fresh = !ec && modified <= now && now - modified < 10min;
			// A disk cache alone cannot establish that an installed project was delisted.
			auto& check = checks[game];
			if (!check.confirmed && (std::ranges::find(data.definitions, game, &cached_definition::game) != data.definitions.end()
				|| (fresh && !utils::io::read_file(path).contains("\"install_type\""))))
			{
				fresh = false;
			}
			if (!online || (fresh && !force)) return {};
			return std::async(std::launch::async, [game, &progress]
			{
				const auto deadline = clock::now() + 8s;
				return utils::http::http_get(endpoint + "?game=" + game, [&](uint64_t, uint64_t)
				{
					return !progress.cancelled() && clock::now() < deadline;
				});
			});
		}

		void load_catalog(snapshot& view, const std::string& game, const bool online, std::future<std::string>& request,
			const fs::path& root, metadata& data)
		{
			const auto path = directory() / (game + ".json");
			const bool fresh = !request.valid();
			auto& check = checks.at(game);
			manifest::catalog items;
			std::string response;
			bool loaded = false;
			if (online && !fresh)
			{
				try
				{
					response = request.get();
					printf("b2 response [GET /launcher?game=%s]: %s\n", game.c_str(), response.c_str());
					items = manifest::parse(response, game, &view.groups[game]);
					const auto prior = utils::io::read_file(path);
					if (prior != response)
					{
						if (prior != check.catalog) migrate_catalog(prior, game, items, root, data);
						utils::io::write_file_atomically(path, response);
					}
					else
					{
						std::error_code ec;
						fs::last_write_time(path, fs::file_time_type::clock::now(), ec);
					}
					loaded = true;
				}
				catch (const std::exception& e)
				{
					printf("Catalog %s: %s\n", game.c_str(), e.what());
					view.refresh = clock::now() + 1min;
				}
			}
			if (!loaded)
			{
				try
				{
					response = utils::io::read_file(path);
					items = manifest::parse(response, game, &view.groups[game]);
					if (!online || !fresh)
					{
						view.messages[game] = online ? localization::entry::patches_cached : localization::entry::patches_offline;
					}
					// Show a warm start without repeating the catalog on every profile change.
					if (!current.load())
					{
						printf("b2 response [GET /launcher?game=%s, cached]: %s\n", game.c_str(), response.c_str());
					}
				}
				catch (const std::exception&)
				{
					view.groups.erase(game);
					view.messages[game] = localization::entry::patches_catalog_failed;
					view.refresh = clock::now() + 1min;
					return;
				}
			}
			if (check.root == root && !check.catalog.empty() && check.catalog != response)
				migrate_catalog(check.catalog, game, items, root, data);
			// A withdrawn variant changes the removal list even with the same version and local files.
			if (check.catalog != response)
			{
				check = { std::move(response) };
			}
			check.root = root;
			check.confirmed |= loaded;
			if (online && (loaded || (fresh && check.confirmed)))
			{
				view.confirmed.insert(game);
			}
			// The manifest supplies both project and variant display order.
			view.projects.insert(view.projects.end(), items.begin(), items.end());
		}

		bool same_script(const manifest::file& observed, const manifest::file& expected)
		{
			return !expected.digest().empty() && (expected.sha256.empty() || observed.sha256 == expected.sha256)
				&& (expected.crc32.empty() || observed.crc32 == expected.crc32);
		}

		std::span<const manifest::file> script_copies(const snapshot& view, const manifest::file& f)
		{
			if (!f.script()) return {};
			const auto folder = f.kind == manifest::install_kind::map_gsc
				? f.path.parent_path().parent_path()
				: f.path.parent_path();
			const auto it = view.script_copies.find(folder);
			if (it == view.script_copies.end()) return {};
			return it->second;
		}

		bool repair_candidate(const snapshot& view, const tool& project, const manifest::file& expected,
			const manifest::file& observed)
		{
			if (manifest::same_path(observed.path, expected.path)) return false;
			if (same_script(observed, expected)) return true;

			// A damaged script has no usable release digest. Only its exact former
			// location qualifies, and never if it belongs to another offered patch.
			const auto old = expected.kind == manifest::install_kind::map_gsc
				? manifest::gsc_folder(project.game_id, script_tree::legacy) / expected.path.parent_path().filename() / expected.path.filename()
				: manifest::gsc_folder(project.game_id, script_tree::legacy) / expected.path.filename();
			if (!manifest::same_path(observed.path, old)) return false;
			return std::ranges::none_of(view.projects, [&](const auto& other)
			{
				return other->game_id == project.game_id && std::ranges::any_of(other->files, [&](const auto& file)
				{
					return file.script() && same_script(observed, file);
				});
			});
		}

		// Treat each verified alternate copy as a removal in the same transaction. The
		// installer rechecks its bytes before moving it and rolls it back on failure.
		void include_script_removals(const snapshot& view, manifest_install::plan& plan)
		{
			std::vector<manifest::file> extra;
			const auto include = [&](const manifest::file& f)
			{
				for (const auto& observed : script_copies(view, f))
					if (!manifest::same_path(observed.path, f.path) && same_script(observed, f)) extra.push_back(observed);
			};
			std::ranges::for_each(plan.remove, include);
			std::ranges::for_each(plan.install, include);
			plan.remove.insert(plan.remove.end(), extra.begin(), extra.end());
		}

		bool observed_match(snapshot& view, const fs::path& path, const manifest::file& f)
		{
			// A historical release, a variant or a just-written file can be
			// inspected several times while building one result.
			auto [it, fresh] = view.observed.try_emplace(path);
			if (fresh) it->second = digests::read(path, false);
			return it->second.matches(f);
		}

		// Archives can contain subdirectories and duplicate filenames in different
		// folders. Search only the locally selected package and never follow junctions.
		std::span<const fs::path> package_candidates(snapshot& view, const fs::path& root, const manifest::file& f)
		{
			if (!f.packaged() || !f.archive) return {};
			const auto dir = manifest::destination(root, { f.package });
			if (!fs::is_directory(dir)) return {};
			auto [index, added] = view.nested.try_emplace(dir);
			if (added)
			{
				for (fs::recursive_directory_iterator it(dir), end; it != end; ++it)
				{
					const auto& path = it->path();
					const auto attributes = GetFileAttributesW(path.c_str());
					if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
						|| !manifest::safe_name(utils::io::path_to_utf8(path.filename())))
					{
						it.disable_recursion_pending();
						continue;
					}
					if (!it->is_regular_file()) continue;
					index->second[path.filename()].push_back(path);
				}
			}
			const auto found = index->second.find(f.path.filename());
			if (found == index->second.end()) return {};
			return found->second;
		}

		fs::path canonical_path(snapshot& view, const fs::path& root, const manifest::file& f)
		{
			const auto direct = manifest::destination(root, f);
			if (!f.packaged() || !f.archive) return direct;
			const auto candidates = package_candidates(view, root, f);
			for (const auto& path : candidates)
			{
				if (observed_match(view, path, f)) return path;
			}
			return candidates.size() == 1 ? candidates.front() : direct;
		}

		void resolve_removals(snapshot& view, const fs::path& root, manifest_install::plan& plan)
		{
			include_script_removals(view, plan);
			// A declared archive member may be nested or share a filename with another
			// member. Resolve each verified removal to a distinct path on disk.
			std::set<fs::path, manifest::path_less> used;
			for (const auto& f : plan.remove)
			{
				if (f.supplemental) used.insert(manifest::destination(root, f));
			}
			for (auto& f : plan.remove)
			{
				if (!f.packaged() || !f.archive || f.supplemental) continue;
				for (const auto& path : package_candidates(view, root, f))
				{
					if (!used.contains(path) && observed_match(view, path, f))
					{
						used.insert(path);
						f.path = path.lexically_relative(root);
						break;
					}
				}
			}
		}

		fs::path installed_path(snapshot& view, const fs::path& root, const manifest::file& f)
		{
			const auto direct = canonical_path(view, root, f);
			for (const auto& observed : script_copies(view, f))
			{
				if (!same_script(observed, f)) continue;
				if (observed_match(view, direct, f)) return direct;
				const auto path = manifest::destination(root, observed);
				if (observed_match(view, path, observed)) return path;
			}
			return direct;
		}

		// Restore only assets recorded locally for one of this release's package roots.
		// Their SHA-256 values protect player edits during update and uninstall.
		std::vector<manifest::file> recorded_assets(const cached_definition& record, const tool& project)
		{
			std::vector<manifest::file> files;
			for (const auto& asset : record.assets)
			{
				const auto base = std::ranges::find_if(project.files, [&](const auto& f)
				{
					return f.packaged() && f.archive && utils::io::path_to_utf8(f.package, true) == asset.folder;
				});
				const auto relative = utils::io::path_from_utf8(asset.name);
				if (base == project.files.end() || !manifest::safe_package_path(relative)
					|| asset.sha256.size() != 64 || asset.sha256.find_first_not_of("0123456789abcdef") != std::string::npos)
				{
					printf("Skipping invalid archive metadata for %s\n", project.id.c_str());
					continue;
				}
				auto f = *base;
				f.path = f.package / relative;
				f.supplemental = true;
				f.sha256 = asset.sha256;
				f.crc32.clear();
				files.push_back(std::move(f));
			}
			return files;
		}

		bool present(snapshot& view, const tool& project, const fs::path& root)
		{
			return std::ranges::any_of(project.own_files(), [&](const auto& f)
			{
				return observed_match(view, installed_path(view, root, f), f);
			});
		}

		bool complete(snapshot& view, const tool& project, const fs::path& root)
		{
			if (project.files.empty()) return false;
			std::set<fs::path, manifest::path_less> used;
			return std::ranges::all_of(project.files, [&](const auto& f)
			{
				if (f.packaged() && f.archive)
				{
					for (const auto& path : package_candidates(view, root, f))
					{
						if (!used.contains(path) && observed_match(view, path, f))
						{
							used.insert(path);
							return true;
						}
					}
					return false;
				}
				return observed_match(view, installed_path(view, root, f), f);
			});
		}

		std::vector<manifest::update> check_updates(update_response& check, std::vector<std::string> hashes,
			std::vector<manifest::observed_file> packages, const std::vector<std::string>& raw, const std::string& game,
			const overlay::progress& progress, const bool cached_only, manifest::checksum_results* script_checks)
		{
			const auto deduplicate = [&]
			{
				std::ranges::sort(hashes);
				hashes.erase(std::ranges::unique(hashes).begin(), hashes.end());
			};
			std::ranges::sort(packages);
			if (cached_only)
			{
				// Expiry schedules the next online check. Play can still use matches
				// for this catalog after another script changed. assemble_rows checks
				// each source on disk, and the installer verifies every removal.
				// Never reuse this list as approval for quarantine.
				if (packages != check.packages) return {};
				return check.results;
			}
			if (script_checks) hashes.insert(hashes.end(), raw.begin(), raw.end());
			deduplicate();
			if (hashes.empty() && packages.empty())
			{
				return {};
			}
			if (packages != check.packages || hashes != check.hashes || clock::now() >= check.expires || (script_checks && !check.script_checks && !check.failed))
			{
				// A failed refresh must not hide a known upgrade. Keep candidates
				// for the same catalog, but discard all quarantine decisions.
				if (packages != check.packages) check.results.clear();
				check.hashes = hashes;
				check.packages = packages;
				check.expires = clock::now() + 1min;
				check.failed = true;
				check.script_checks.reset();
				manifest::checksum_results verified;
				std::vector<manifest::update> results;
				const auto request = [&](const std::string& body)
				{
					const auto response = utils::http::http_post(endpoint + "/updates", body,
						{ "Content-Type: application/json", "Accept: application/json" },
						[&](uint64_t, uint64_t) { return !progress.cancelled(); });
					printf("b2 response [POST /launcher/updates, game=%s]: %s\n", game.c_str(), response.c_str());
					return response;
				};
				// Keep package matches separate. Identical bytes under mods/ must never
				// exempt a loose file from raw quarantine.
				for (size_t offset = 0; offset < packages.size(); offset += 2000)
				{
					const auto batch = std::span(packages).subspan(offset, std::min<size_t>(2000, packages.size() - offset));
					auto found = manifest::parse_updates(request(manifest::package_request(game, batch)), game);
					results.insert(results.end(), found.begin(), found.end());
				}
				for (size_t offset = 0; offset < hashes.size(); offset += 500)
				{
					const auto end = std::min(hashes.size(), offset + 500);
					const auto body = manifest::update_request(game, { hashes.begin() + offset, hashes.begin() + end });
					const auto response = request(body);
					manifest::checksum_results answers;
					auto batch = manifest::parse_updates(response, game, script_checks ? &answers : nullptr);
					if (script_checks)
					{
						if (answers.size() != end - offset || !std::all_of(hashes.begin() + offset, hashes.begin() + end,
							[&](const auto& hash) { return answers.contains(hash); }))
						{
							throw std::runtime_error(localization::c_str(localization::entry::patches_err_check_failed));
						}
						verified.merge(answers);
					}
					results.insert(results.end(), batch.begin(), batch.end());
				}
				check.results = std::move(results);
				check.failed = false;
				if (script_checks) check.script_checks = std::move(verified);
				check.expires = clock::now() + 10min;
			}
			// A failed check cannot rule out a successor for a withdrawn project.
			if (check.failed)
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_check_failed));
			}
			if (script_checks && check.script_checks) *script_checks = *check.script_checks;
			return check.results;
		}

		void inspect(row& item, snapshot& view, const fs::path& root, const bool online)
		{
			auto& info = item.info;
			const auto& p = *info.def;
			const auto& local = item.previous && !info.needs_choice ? *item.previous : p;
			info.installed = std::ranges::any_of(local.own_files(), [&](const auto& f)
			{
				const auto check = [&](const fs::path& path)
				{
					if (!fs::is_regular_file(path))
					{
						return false;
					}
					if (p.variant_id.empty() || observed_match(view, path, f))
					{
						return true;
					}
					// Variants can ship different bytes to the same destination.
					return !std::ranges::any_of(view.projects, [&](const auto& other)
					{
						return other->game_id == p.game_id && other->id == p.id && other->variant_id != p.variant_id
							&& std::ranges::any_of(other->own_files(), [&](const auto& candidate)
							{
								return manifest::same_path(candidate.path, f.path) && observed_match(view, path, candidate);
							});
					});
				};
				if (f.packaged() && f.archive)
				{
					return std::ranges::any_of(package_candidates(view, root, f), check);
				}
				return check(installed_path(view, root, f));
			});
			info.legacy_repair = std::ranges::any_of(p.own_files(), [&](const auto& f)
			{
				return std::ranges::any_of(script_copies(view, f), [&](const auto& observed)
				{
					return repair_candidate(view, p, f, observed)
						&& observed_match(view, manifest::destination(root, observed), observed);
				});
			});
			info.installed |= info.legacy_repair;
			// A file at the expected path may be an edited or unrelated script.
			const bool latest = complete(view, p, root);
			const bool previous = !latest && info.installed && &local != &p && complete(view, local, root);
			// Localized packages can have identical IWDs at identical paths. Only
			// a complete file set or a matched updater result identifies a language.
			if (!p.variant_id.empty() && std::ranges::any_of(p.own_files(), &manifest::file::packaged))
			{
				const bool partial = info.installed;
				info.installed = latest || previous || (item.recognized && item.previous && !info.needs_choice
					&& present(view, local, root));
				// A profile can offer to restore the selected language without
				// claiming that a shared file identifies an installed language.
				if (!info.installed && partial && item.managed && info.wanted && info.status == state::ready)
					info.status = state::repair_available;
			}
			info.installed_version = latest ? p.version : previous ? local.version : std::string{};
			// A collision at the expected filename can offer Repair, but it
			// cannot count as an installed release or authorize an uninstall.
			if (info.installed && !latest && !previous && !present(view, local, root))
			{
				info.installed = false;
				if (info.status == state::ready) info.status = state::repair_available;
			}
			if (info.status == state::unavailable || info.status == state::delisted)
			{
				return;
			}
			if (latest)
			{
				// An archive can change only its unlisted assets between releases.
				if (info.status == state::update_available && item.previous && local.version_id != p.version_id
					&& std::ranges::any_of(p.files, [](const auto& f) { return f.packaged() && f.archive; }))
				{
					info.installed_version = local.version;
					return;
				}
				info.installed = true;
				// The new patch may already be on disk alongside an old add-on or branch.
				const bool cleanup = std::ranges::any_of(item.obsolete, [&](const auto& f)
				{
					return std::ranges::none_of(p.files, [&](const auto& next)
					{
						return manifest::same_path(next.path, f.path) && observed_match(view, installed_path(view, root, next), f);
					})
						&& observed_match(view, installed_path(view, root, f), f);
				});
				info.status = cleanup ? state::update_available
					: info.legacy_repair ? state::repair_available : state::ready;
			}
			else if (info.installed && info.status != state::update_available)
			{
				info.status = previous ? state::ready : state::repair_available;
			}
			else if (!info.installed && info.status != state::repair_available && !online && !std::ranges::all_of(p.files, [&](const auto& f)
			{
				if (observed_match(view, installed_path(view, root, f), f)) return true;
				// Archives are cached by release and URL. Staging verifies the selected members.
				if (f.packaged() && f.archive) return manifest_install::prepared(f, directory() / "files");
				return observed_match(view, directory() / "files" / f.digest(), f);
			}))
			{
				info.status = state::unavailable;
			}
		}

		void check_dependencies(snapshot& view)
		{
			for (auto& item : view.rows)
			{
				if (item.info.status == state::loading || item.info.status == state::delisted) continue;
				try
				{
					const auto required = manifest::resolve(view.projects, *item.info.def, view.selected);
					for (const auto& dependency : required)
					{
						if (dependency == item.info.def) continue;
						const auto parent = std::ranges::find_if(view.rows, [&](const row& candidate)
						{
							return candidate.info.def == dependency;
						});
						if (parent == view.rows.end() || parent->info.needs_choice
							|| parent->info.status == state::unavailable
							|| (parent->info.status == state::repair_available && parent->info.installed_version.empty()))
						{
							item.info.status = state::unavailable;
							break;
						}
					}
				}
				catch (const std::exception&)
				{
					item.info.status = state::unavailable;
				}
			}
		}

		void assemble_rows(snapshot& view, const metadata& data, config::tool_selections selection,
			const fs::path& root, const bool online, const manifest::catalog& known, const std::vector<const tool*>& migrated,
			std::vector<manifest::update> updates, const std::unordered_set<std::string>& pending)
		{
			// The updater can return the first variant when only shared files match.
			// Discard that guess before it can override a profile choice or authorize an update.
			std::unordered_set<std::string> repair_choices;
			std::erase_if(updates, [&](const manifest::update& update)
			{
				const auto& source = update.installed;
				const auto files = source.own_files();
				if (source.variant_id.empty() || source.id != update.target
					|| !std::ranges::any_of(files, &manifest::file::packaged)) return false;

				std::vector<const manifest::file*> matched;
				std::set<fs::path, manifest::path_less> used;
				for (const auto& f : files)
				{
					if (f.packaged() && f.archive)
					{
						for (const auto& path : package_candidates(view, root, f))
						{
							if (!used.contains(path) && observed_match(view, path, f))
							{
								used.insert(path);
								matched.push_back(&f);
								break;
							}
						}
					}
					else if (observed_match(view, installed_path(view, root, f), f))
					{
						matched.push_back(&f);
					}
				}
				if (matched.empty() || matched.size() == files.size()) return false;
				const auto shares_matches = [&](const auto& candidate)
				{
					return candidate->id == source.id && std::ranges::all_of(matched, [&](const auto* f)
					{
						return std::ranges::any_of(candidate->own_files(), [&](const auto& other)
						{
							return manifest::same_path(f->path, other.path) && f->digest() == other.digest();
						});
					});
				};
				if (!std::ranges::any_of(view.projects, [&](const auto& other)
					{ return other->variant_id != source.variant_id && shares_matches(other); })) return false;

				// With no matching archive metadata, only an explicit choice may replace damaged files.
				if (std::ranges::none_of(std::span(known).subspan(view.projects.size()), shares_matches))
				{
					for (const auto& candidate : view.projects)
						if (shares_matches(candidate)) repair_choices.insert(candidate->selection_key());
				}
				return true;
			});

			std::unordered_set<std::string> retired_choices;
			for (const auto& p : view.projects)
			{
				if (pending.contains(p->id))
				{
					view.rows.push_back({ { p, state::loading }, p->selection_key() });
					continue;
				}
				row item{ { p, state::ready }, p->selection_key() };
				const auto remember = [&](const tool& source)
				{
					item.add_alias(source.selection_key());
					if (const auto alias = legacy_match(source); alias != legacy_paths.end() &&
						std::ranges::count_if(view.projects, [&](const auto& other) { return legacy_match(*other) == alias; }) <= 1)
					{
						item.add_alias(alias->key);
					}
				};
				// Pick the displayed version independently of response order. The timer
				// itself takes precedence over a plugin superseded by that timer.
				const auto priority = [&](const tool& source)
				{
					return std::tuple{ source.id != p->id, source.variant_id != p->variant_id, source.selection_key() };
				};
				for (const auto& update : updates)
				{
					if (update.installed.game_id != p->game_id || update.target != p->id
						|| update.version_id != p->version_id || !present(view, update.installed, root))
					{
						continue;
					}
					item.info.installed_affects_launch |= update.installed.affects_launch();
					const bool withdrawn = update.installed.variant_id != p->variant_id && !p->variant_id.empty()
						&& !merges_variants(view.projects, update.installed, *p);
					if (withdrawn)
					{
						if (std::ranges::any_of(view.projects, [&](const auto& sibling)
						{
							return sibling->game_id == p->game_id && sibling->id == p->id
								&& sibling->variant_id == update.installed.variant_id;
						}))
						{
							continue;
						}
						item.info.needs_choice = true;
						item.add_alias(update.installed.selection_key());
						if (retired_choices.insert(update.installed.selection_key()).second)
						{
							item.info.retired.push_back({ update.installed.variant_name, update.installed.version });
						}
					}
					else
					{
						remember(update.installed);
					}
					if (!item.previous || priority(update.installed) < priority(*item.previous))
					{
						item.previous = std::make_shared<tool>(update.installed);
						item.recognized = true;
					}
					if (update.available || withdrawn)
					{
						item.info.status = state::update_available;
						item.collect_removals(update);
					}
				}
				for (size_t i = 0; i < data.definitions.size(); ++i)
				{
					const auto& old = known[view.projects.size() + i];
					const auto same_choice = old->selection_key() == item.selection
						|| std::ranges::contains(item.aliases, old->selection_key());
					if (old->game_id == p->game_id && (same_choice || migrated[i] == p.get()))
					{
						auto assets = recorded_assets(data.definitions[i], *old);
						item.assets.insert(item.assets.end(), assets.begin(), assets.end());
						item.add_alias(data.definitions[i].selection);
						if (!item.previous && present(view, *old, root))
						{
							item.previous = old;
						}
					}
				}
				const auto& selected = ids(selection, p->game_id);
				remember(*p);
				if (item.previous && !item.info.needs_choice) remember(*item.previous);
				item.include_replacements(data.replacements);
				item.info.wanted = std::ranges::contains(selected, item.selection)
					|| (!item.info.needs_choice && std::ranges::any_of(item.aliases, [&](const auto& alias)
						{ return std::ranges::contains(selected, alias); }));
				item.managed = data.configured.contains(item.selection)
					|| std::ranges::any_of(item.aliases, [&](const auto& alias) { return data.configured.contains(alias); });
				if (item.info.wanted)
				{
					view.selected.push_back(p);
				}
				view.rows.push_back(std::move(item));
			}
			for (auto& item : view.rows)
			{
				if (item.info.status == state::loading) continue;
				inspect(item, view, root, online);
				if (!item.info.installed && item.info.status == state::ready && repair_choices.contains(item.selection))
				{
					item.info.choose_repair = true;
					item.info.status = state::repair_available;
				}
			}
			check_dependencies(view);

			if (!pending.empty()) return;

			// Only unmatched historical definitions qualify. Migrated projects and withdrawn choices
			// are already managed by their live rows, possibly under another ID.
			for (size_t i = 0; i < data.definitions.size(); ++i)
			{
				const auto& record = data.definitions[i];
				if (std::ranges::any_of(view.rows, [&](const row& item)
				{
					return item.info.def->game_id == record.game && (item.selection == record.selection
						|| std::ranges::contains(item.aliases, record.selection));
				}))
				{
					continue;
				}
				if (!view.confirmed.contains(record.game))
				{
					// An absent catalog cannot retire an installed plugin or waive its conflicts.
					for (const auto& file : known[view.projects.size() + i]->files)
						if (file.kind == manifest::install_kind::plugin && fs::is_regular_file(root / file.path))
							view.unresolved_plugin = true;
					continue;
				}
				if (!present(view, *known[view.projects.size() + i], root)) continue;
				auto retired = std::make_shared<tool>(*known[view.projects.size() + i]);
				retired->docs_url.clear();
				row item{ { retired, state::delisted }, record.selection };
				item.assets = recorded_assets(record, *retired);
				if (const auto alias = legacy_match(*retired); alias != legacy_paths.end())
				{
					item.aliases.push_back(alias->key);
				}
				inspect(item, view, root, online);
				view.rows.push_back(std::move(item));
			}
		}

		void build_rows(snapshot& view, const std::string& game, metadata& data, config::tool_selections selection,
			const fs::path& root, const bool online, const overlay::progress& progress, const bool launching, const bool scan_scripts,
			cached_check& check, file_readers& readers, const std::function<void(snapshot)>& publish, const tool* action, const bool reconcile)
		{
			if (!view.groups.contains(game))
			{
				for (const auto& legacy : legacy_paths)
					if (legacy.key.starts_with(game + "_") && legacy.path.ends_with(".dll") && fs::is_regular_file(root / legacy.path))
						view.unresolved_plugin = true;
			}
			manifest::catalog known = view.projects;
			std::vector<const tool*> migrated;
			// Discard unusable historical data from this scan. The live catalog
			// and files on disk are sufficient to recognize supported releases.
			std::erase_if(data.definitions, [&](const auto& record)
			{
				try
				{
					const auto groups = view.groups.find(record.game);
					const auto old = manifest::parse_cached_project(record.project, record.game,
						groups == view.groups.end() ? std::span<const manifest::group>{} : groups->second);
					const auto choice = std::ranges::find(old, record.selection, &tool::selection_key);
					if (choice == old.end() || (*choice)->unavailable) return true;
					known.push_back(*choice);
					migrated.push_back(legacy_target(view.projects, **choice));
					return false;
				}
				catch (const std::exception& e)
				{
					printf("Ignoring invalid cached project: %s\n", e.what());
					return true;
				}
			});

			// Limit open handles to likely mutations. A background refresh must
			// not hold client files open across the Plutonium updater or during
			// slow requests that Play can interrupt. Recheck mutations at commit.
			std::unordered_set<std::string> protect;
			if (action || reconcile)
			{
				for (const auto& project : known)
				{
					if (action && (project->id == action->id || project->addon_for == action->id
						|| action->addon_for == project->id || manifest::conflicts(*project, *action)))
						protect.insert(project->id);
					if (reconcile && (launching || !std::ranges::contains(ids(selection, game), project->selection_key())))
						protect.insert(project->id);
				}
			}
			const auto canonical = manifest::gsc_folder(game, script_tree::raw);
			auto& copies = view.script_copies[canonical];
			std::map<fs::path, std::future<digests>, manifest::path_less> jobs;
			std::vector<fs::path> loose, scanned_scripts, raw_scripts;
			std::multimap<fs::path, const manifest::file*, manifest::path_less> declared_scripts;
			std::map<std::string, std::vector<fs::path>> packages;
			const auto enqueue = [&](const fs::path& path, const bool priority, const bool protect = false)
			{
				if (!fs::is_regular_file(path)) return false;
				auto [it, added] = jobs.try_emplace(path);
				if (added) it->second = readers.submit(path, priority, progress, protect);
				return added;
			};
			// Loose files share one checksums request. Keep variants together so
			// that a shared IWD cannot make a partially checked language selectable.
			for (const auto& project : known)
			{
				for (const auto& f : project->files)
				{
					if (f.packaged()) continue;
					const auto path = canonical_path(view, root, f);
					if (f.script()) declared_scripts.emplace(f.path, &f);
					if (enqueue(path, f.script(), protect.contains(project->id))) loose.push_back(path);
				}
			}
			for (const auto& entry : legacy_paths)
			{
				if (!entry.key.starts_with(game + "_")) continue;
				const auto path = manifest::destination(root, { entry.path });
				if (enqueue(path, true)) loose.push_back(path);
			}
			quarantine::scan(root, game, script_tree::legacy, progress, [&](const fs::path& path)
			{
				if (enqueue(path, true)) loose.push_back(path);
				scanned_scripts.push_back(path);
			});
			const bool cached_only = launching || view.messages.contains(game);
			// A successor can be a mod with no GSC in today's catalog. Discover
			// loose scripts by content, even on a fresh install or offline Play.
			quarantine::scan(root, game, script_tree::raw, progress, [&](const fs::path& path)
			{
				if (_wcsicmp(path.extension().c_str(), L".gsc") == 0)
				{
					if (enqueue(path, true)) loose.push_back(path);
					scanned_scripts.push_back(path);
				}
				else if (scan_scripts && !cached_only && online && enqueue(path, true))
					raw_scripts.push_back(path);
			});
			for (const auto& project : known)
			{
				for (const auto& f : project->files)
				{
					if (!f.packaged()) continue;
					const auto add_package_path = [&](const fs::path& path)
					{
						enqueue(path, false, protect.contains(project->id));
						if (!jobs.contains(path)) return;
						auto& paths = packages[project->id];
						if (!std::ranges::contains(paths, path)) paths.push_back(path);
					};
					if (f.archive)
					{
						for (const auto& path : package_candidates(view, root, f)) add_package_path(path);
					}
					else add_package_path(manifest::destination(root, f));
				}
			}
			// Extra archive members are archive defaults, not updater inputs.
			std::vector<fs::path> extras;
			if (action)
			{
				for (size_t i = 0; i < data.definitions.size(); ++i)
				{
					const auto& old = *known[view.projects.size() + i];
					if (!protect.contains(old.id)) continue;
					for (const auto& asset : recorded_assets(data.definitions[i], old))
					{
						const auto path = manifest::destination(root, asset);
						if (enqueue(path, false, true)) extras.push_back(path);
					}
				}
			}
			const auto collect = [&](const fs::path& path) -> const digests&
			{
				auto [it, fresh] = view.observed.try_emplace(path);
				if (fresh) it->second = jobs.at(path).get();
				return it->second;
			};
			const auto hashes = [&](const std::vector<fs::path>& paths)
			{
				std::vector<std::string> result;
				for (const auto& path : paths)
				{
					const auto& hash = collect(path);
					if (hash.sha256.empty()) continue;
					result.push_back(hash.crc32);
					result.push_back(hash.sha256);
				}
				return result;
			};
			for (const auto& path : scanned_scripts)
			{
				const auto& hash = collect(path);
				if (hash.sha256.empty()) continue;
				const auto relative = path.lexically_relative(root);
				// Only a matching name AND digest give a canonical file priority.
				// A user may put a different known patch at that same path.
				const auto [first, last] = declared_scripts.equal_range(relative);
				if (std::any_of(first, last, [&](const auto& entry) { return hash.matches(*entry.second); })) continue;
				copies.push_back({ relative, {}, hash.crc32, hash.sha256 });
			}

			std::vector<manifest::update> updates;
			const auto raw = hashes(raw_scripts);
			const auto request = [&](update_response& response, std::vector<std::string> scripts,
				std::vector<manifest::observed_file> files, manifest::checksum_results* answers)
			{
				if (progress.cancelled() || !(launching || (online && view.groups.contains(game)))) return;
				try
				{
					auto found = check_updates(response, std::move(scripts), std::move(files), raw, game, progress, cached_only, answers);
					updates.insert(updates.end(), found.begin(), found.end());
				}
				catch (const std::exception& e)
				{
					printf("Could not check installed %s tools: %s\n", game.c_str(), e.what());
					if (response.failed) updates.insert(updates.end(), response.results.begin(), response.results.end());
					view.messages.try_emplace(game, localization::entry::patches_check_failed);
					view.confirmed.erase(game);
					view.refresh = clock::now() + 1min;
				}
			};
			request(check.loose, hashes(loose), {}, scan_scripts ? &view.script_checks[game] : nullptr);
			while (!packages.empty() && !progress.cancelled())
			{
				if (publish)
				{
					std::unordered_set<std::string> pending;
					for (const auto& [id, _] : packages) pending.insert(id);
					auto partial = view;
					assemble_rows(partial, data, selection, root, online, known, migrated, updates, pending);
					partial.finish_scan();
					publish(std::move(partial));
				}

				// Process whichever project finishes first, not the first one in the catalog.
				const auto ready = [&](const auto& package)
				{
					return std::ranges::all_of(package.second, [&](const fs::path& path)
					{
						return view.observed.contains(path) || jobs.at(path).wait_for(0ms) == std::future_status::ready;
					});
				};
				auto it = std::ranges::find_if(packages, ready);
				while (it == packages.end())
				{
					if (progress.cancelled()) return;
					std::this_thread::sleep_for(5ms);
					it = std::ranges::find_if(packages, ready);
				}
				std::vector<manifest::observed_file> files;
				for (const auto& path : it->second)
				{
					const auto& hash = collect(path);
					if (hash.sha256.empty()) continue;
					const auto relative = utils::io::path_to_utf8(path.lexically_relative(root), true);
					files.emplace_back(relative, hash.crc32);
					files.emplace_back(relative, hash.sha256);
				}
				request(check.packages[it->first], {}, std::move(files), nullptr);
				packages.erase(it);
			}
			for (const auto& path : extras) collect(path);
			if (!progress.cancelled()) assemble_rows(view, data, selection, root, online, known, migrated, std::move(updates), {});
		}

		std::map<fs::path, digests, manifest::path_less> take_checks(snapshot& view, const fs::path& root,
			const manifest_install::plan& plan)
		{
			std::map<fs::path, digests, manifest::path_less> guarded;
			const auto take = [&](const fs::path& path)
			{
				auto node = view.observed.extract(path);
				if (node && node.mapped().guard) guarded.insert(std::move(node));
			};
			for (const auto& f : plan.remove) take(manifest::destination(root, f));
			for (const auto& f : plan.preserve) take(manifest::destination(root, f));
			for (const auto& f : plan.install)
			{
				if (f.packaged() && f.archive)
				{
					for (const auto& path : package_candidates(view, root, f)) take(path);
				}
				else take(canonical_path(view, root, f));
				take(manifest::destination(root, f));
			}
			view.nested.clear();
			// Other independent updates may still need the remaining handles.
			return guarded;
		}

		void uninstall_delisted(snapshot& view, metadata& data, const fs::path& root,
			const overlay::progress& progress, const tool& clicked)
		{
			const auto it = std::ranges::find_if(view.rows, [&](const row& item)
			{
				return item.info.status == state::delisted && item.info.def->game_id == clicked.game_id
					&& item.selection == clicked.selection_key() && item.info.def->json == clicked.json;
			});
			if (it == view.rows.end())
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_delisted));
			}
			manifest_install::plan plan;
			const auto selection = it->selection;
			const auto removing = [&](const row& item)
			{
				return item.info.def->game_id == clicked.game_id
					&& (item.selection == selection || item.info.def->addon_for == clicked.id);
			};
			for (const auto& item : view.rows)
			{
				if (!removing(item)) continue;
				const auto& files = (item.previous ? item.previous : item.info.def)->files;
				plan.remove.insert(plan.remove.end(), files.begin(), files.end());
				plan.remove.insert(plan.remove.end(), item.assets.begin(), item.assets.end());
				std::erase_if(data.definitions, [&](const cached_definition& record)
				{
					return record.game == clicked.game_id && record.selection == item.selection;
				});
			}
			resolve_removals(view, root, plan);
			manifest_install::apply(plan, root, directory() / "files", false, progress, [&]
			{
				save_metadata(root, data);
				std::erase_if(view.rows, [&](const row& item) { return item.info.status == state::delisted && removing(item); });
			}, nullptr, take_checks(view, root, plan));
		}

		std::string tool_label(const tool& p)
		{
			return p.variant_name.empty() ? p.name : p.name + " (" + p.variant_name + ")";
		}

		// Profile changes belong to the UI thread, including the no-conflict case.
		bool save_selection(const std::optional<config::tool_selections>& selection)
		{
			auto previous = std::exchange(config::info.wanted_tools, selection);
			if (config::save()) return true;
			config::info.wanted_tools = std::move(previous);
			return false;
		}

		struct install_review
		{
			const config::user_config& settings;
			const tool& target;
			bool saved = false;

			bool save(const overlay::progress& progress)
			{
				saved = progress.review_install(tool_label(target), {}, [selection = settings.wanted_tools]
				{
					if (!save_selection(selection))
						throw std::runtime_error(localization::format(
							localization::entry::tools_err_save_profile_tools_detail, config::save_error()));
				});
				return saved;
			}
		};

		void record_packages(metadata& data, const manifest::catalog& installing, const manifest_install::package_output& extracted)
		{
			for (const auto& p : installing)
			{
				// Catalog members are verified directly from disk. Archive-only
				// defaults need their original hashes to protect edits and files
				// that predated extraction. They never identify an installation.
				cached_definition defaults{ p->game_id, p->selection_key(), p->json };
				for (const auto& f : extracted.assets)
				{
					if (std::ranges::any_of(p->files, [&](const auto& member)
					{
						return member.archive && member.package == f.package && member.url == f.url;
					}))
					{
						defaults.assets.push_back({ utils::io::path_to_utf8(f.package, true),
							utils::io::path_to_utf8(f.path.lexically_relative(f.package), true), f.sha256 });
					}
				}
				if (!defaults.assets.empty())
					data.definitions.push_back(std::move(defaults));
			}
		}

		void check_plugin_replacement(const snapshot& view, const fs::path& root, const manifest_install::plan& plan)
		{
			const auto plugin = [](const manifest::file& f) { return f.kind == manifest::install_kind::plugin; };
			if (!std::ranges::any_of(plan.install, plugin)) return;
			if (view.unresolved_plugin)
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_plugin_check));

			// A successor can be GSC-only while its predecessor's DLL still loads.
			// Check the observed catalog, archive and legacy files, even across launch batches.
			const auto folder = root / "plugins";
			for (const auto& [path, observed] : view.observed)
			{
				if (!manifest::same_path(path.parent_path(), folder) || !fs::is_regular_file(path)) continue;
				const auto targets = [&](const auto& f) { return plugin(f) && manifest::same_path(path, root / f.path); };
				if (std::ranges::any_of(plan.install, targets)) continue;
				if (std::ranges::any_of(plan.remove, [&](const auto& f) { return targets(f) && observed.matches(f); })) continue;
				throw std::runtime_error(localization::format(localization::entry::patches_err_remove_conflict,
					utils::io::path_to_utf8(path.filename())));
			}
		}

		bool apply(snapshot& view, metadata& data, const fs::path& root, const bool online,
			const overlay::progress& progress, const std::string& update_game, const tool_info* clicked, const bool uninstalling,
			install_review* review = nullptr)
		{
			if (clicked && clicked->status == state::delisted)
			{
				uninstall_delisted(view, data, root, progress, *clicked->def);
				return true;
			}
			manifest_install::plan plan;
			manifest::catalog wanted;
			std::vector<project_ptr> installing;
			std::vector<overlay::tool_removal> removals;
			const auto choosing = [&](const row& item)
			{
				const auto& p = *item.info.def;
				return clicked && clicked->def->game_id == p.game_id && clicked->def->id == p.id
					&& clicked->def->version_id == p.version_id;
			};
			if (review && !std::ranges::any_of(view.rows, [&](const row& item)
				{
					return choosing(item) && item.info.def->variant_id == clicked->def->variant_id
						&& item.info.def->json == clicked->def->json && item.info.wanted
						&& (!clicked->outdated() || item.info.outdated() || complete(view, *item.info.def, root))
						&& item.info.status != state::unavailable && item.info.status != state::delisted;
				}))
			{
				// A refresh between display and click may have withdrawn the target.
				queued = true;
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_stale));
			}
			// Don't let a refresh pick a winner when the player has two variants on disk.
			std::map<std::pair<std::string, std::string>, size_t> installed;
			for (const auto& item : view.rows)
			{
				const auto& p = *item.info.def;
				if (item.info.installed && !p.variant_id.empty())
				{
					++installed[{ p.game_id, p.id }];
				}
			}
			const auto defer = [&](const row& item)
			{
				const auto& p = *item.info.def;
				return item.info.status == state::delisted
					|| (!choosing(item) && (item.info.needs_choice || installed[{ p.game_id, p.id }] > 1));
			};
			const auto forget = [&](const row& item)
			{
				// Keep older profiles usable even when the first action is a switch or removal.
				const auto& game = item.info.def->game_id;
				for (const auto& alias : item.aliases)
				{
					if (alias != item.selection)
					{
						std::erase_if(data.replacements, [&](const replacement& link)
						{
							return link.game == game && link.from == alias;
						});
						data.replacements.push_back({ game, alias, item.selection });
					}
				}
				std::erase_if(data.definitions, [&](const cached_definition& record)
				{
					return record.game == item.info.def->game_id && (record.selection == item.selection
						|| std::ranges::contains(item.aliases, record.selection));
				});
			};
			for (const auto& item : view.rows)
			{
				if (defer(item) || !item.info.wanted || item.info.status == state::unavailable)
				{
					continue;
				}
				for (const auto& p : manifest::resolve(view.projects, *item.info.def, view.selected))
				{
					if (std::ranges::any_of(wanted, [&](const auto& other) { return manifest::conflicts(*other, *p); }))
					{
						throw std::runtime_error(localization::c_str(localization::entry::patches_err_conflict));
					}
					if (!std::ranges::contains(wanted, p))
					{
						wanted.push_back(p);
					}
				}
			}

			// A replacement can use the same path as a conflicting project. Schedule the
			// verified removals first so those bytes don't look like an edited new install.
			const bool removing_parent = uninstalling && clicked && std::ranges::any_of(view.rows, choosing);
			const auto removing_addon = [&](const row& item)
			{
				return removing_parent && item.info.def->game_id == clicked->def->game_id
					&& item.info.def->addon_for == clicked->def->id;
			};
			for (auto& item : view.rows)
			{
				auto& info = item.info;
				// The installer only removes verified files, including on an explicit uninstall.
				if (removing_addon(item) || (uninstalling && choosing(item) && !info.def->addon_for.empty()
					&& clicked->def->variant_id == info.def->variant_id && info.status == state::unavailable))
				{
					const auto& files = (item.previous ? item.previous : info.def)->files;
					plan.remove.insert(plan.remove.end(), files.begin(), files.end());
					plan.remove.insert(plan.remove.end(), item.assets.begin(), item.assets.end());
					forget(item);
					continue;
				}
				if (defer(item) || info.status == state::unavailable)
				{
					// needs_choice is set only after verifying the withdrawn files on disk.
					if ((info.installed || info.needs_choice) && std::ranges::any_of(wanted, [&](const auto& other)
						{ return manifest::conflicts(*info.def, *other); }))
					{
						if (info.needs_choice)
						{
							throw std::runtime_error(localization::format(localization::entry::patches_err_choose_first, info.def->name));
						}
						if (info.status == state::delisted)
						{
							throw std::runtime_error(localization::format(localization::entry::patches_err_uninstall_first, info.def->name));
						}
						throw std::runtime_error(localization::format(localization::entry::patches_err_unavailable, info.def->name));
					}
					continue;
				}
				info.wanted = std::ranges::contains(wanted, info.def);
				if (info.wanted)
				{
					continue;
				}
				const auto& p = *info.def;
				const auto& local = item.previous ? *item.previous : p;
				if (info.needs_choice && (!info.installed || local.variant_id != p.variant_id))
				{
					continue;
				}
				const auto uninstall = choosing(item) && clicked->def->variant_id == p.variant_id;
				const auto switching = info.installed && choosing(item) && clicked->def->variant_id != p.variant_id
					&& std::ranges::find(wanted, clicked->def->id, &tool::id) != wanted.end();
				// An edited branch is not an installed release, but it can
				// still load beside its replacement. Don't enable both.
				if ((info.installed || (item.managed && info.status == state::repair_available))
					&& std::ranges::any_of(wanted, [&](const auto& other) { return manifest::conflicts(p, *other); })
					&& ((item.managed || switching) ? !complete(view, local, root) : present(view, local, root)))
				{
					throw std::runtime_error(localization::format(localization::entry::patches_err_remove_conflict, p.name));
				}
				if ((item.managed && info.installed) || uninstall || switching)
				{
					// Collect whole projects at the point where they actually leave the
					// profile. Replacing files or switching a project's variant is implicit.
					if (review && !choosing(item) && (info.installed || std::ranges::any_of(local.files,
						[&](const auto& f) { return observed_match(view, installed_path(view, root, f), f); })))
						removals.push_back({ tool_label(local), local.game_id });
					plan.remove.insert(plan.remove.end(), local.files.begin(), local.files.end());
					// Both a current copy and a superseded script can still load together.
					if (&local != &p && complete(view, p, root))
						plan.remove.insert(plan.remove.end(), p.files.begin(), p.files.end());
					plan.remove.insert(plan.remove.end(), item.assets.begin(), item.assets.end());
					plan.remove.insert(plan.remove.end(), item.obsolete.begin(), item.obsolete.end());
					forget(item);
				}
			}

			for (auto& item : view.rows)
			{
				auto& info = item.info;
				const auto& p = *info.def;
				const bool explicit_action = choosing(item) && clicked->def->variant_id == p.variant_id;
				const auto& local = item.previous ? *item.previous : p;
				if (defer(item) || info.status == state::unavailable || !info.wanted)
				{
					continue;
				}
				const bool update = (info.needs_choice && explicit_action)
					|| (info.status == state::update_available && (explicit_action || p.game_id == update_game));
				const bool repair = explicit_action && clicked->can_repair() && info.status == state::repair_available
					&& (!info.legacy_repair || clicked->legacy_repair);
				const auto replacing = std::ranges::any_of(p.files, [&](const auto& f)
				{
					return std::ranges::any_of(plan.remove, [&](const auto& old) { return manifest::same_path(old.path, f.path); });
				});
				if (!repair && !update && !replacing && (info.status == state::repair_available || info.installed))
				{
					continue;
				}
				if (update)
				{
					plan.remove.insert(plan.remove.end(), item.obsolete.begin(), item.obsolete.end());
				}
				if (repair)
				{
					for (const auto& f : local.files)
					{
						if (std::ranges::any_of(p.files, [&](const auto& next) { return manifest::same_path(next.path, f.path); }))
						{
							plan.remove.push_back(f);
						}
					}
				}
				for (const auto& f : p.files)
				{
					plan.install.push_back(f);
					if (repair)
					{
						plan.repair.push_back(f.path);
						for (const auto& observed : script_copies(view, f))
						{
							if (manifest::same_path(observed.path, f.path)) continue;
							if (same_script(observed, f))
								plan.relocate.try_emplace(f.path, observed);
							else if (info.legacy_repair && repair_candidate(view, p, f, observed))
								plan.preserve.push_back(observed);
						}
					}
				}
				forget(item);
				plan.remove.insert(plan.remove.end(), item.assets.begin(), item.assets.end());
				installing.push_back(info.def);
			}

			check_plugin_replacement(view, root, plan);
			if (review)
			{
				if (!removals.empty() && !progress.review_install(tool_label(review->target), std::move(removals), {}))
					return false;
				// A failed replacement must keep the original selection, even for
				// silent switches between variants. New installs can still be retried.
				if (plan.remove.empty() && !review->save(progress)) return false;
			}
			if (plan.remove.empty() && plan.install.empty())
			{
				return false;
			}
			manifest_install::package_output extracted;
			resolve_removals(view, root, plan);
			manifest_install::apply(plan, root, directory() / "files", online, progress, [&]
			{
				record_packages(data, installing, extracted);
				if (review && !review->saved)
				{
					// Both records belong to the same replacement as the staged files.
					const auto original = read_metadata(metadata_path(root));
					save_metadata(root, data);
					try
					{
						if (!review->save(progress))
							throw std::runtime_error(localization::c_str(localization::entry::tools_err_could_not_apply_profile));
					}
					catch (...)
					{
						save_metadata(root, original);
						throw;
					}
				}
				else save_metadata(root, data);
				std::erase_if(view.rows, [&](const row& item) { return item.info.status == state::delisted && removing_addon(item); });
				for (auto& item : view.rows)
				{
					if (choosing(item) || std::ranges::contains(installing, item.info.def))
					{
						item.info.needs_choice = false;
						if (item.info.choose_repair)
						{
							item.info.choose_repair = false;
							item.info.status = state::ready;
						}
						item.info.retired.clear();
						item.info.installed_affects_launch = false;
						item.previous.reset();
					}
				}
			}, &extracted, take_checks(view, root, plan));
			view.observed.merge(extracted.unchanged);
			return true;
		}

		// A dependency, variant switch or shared destination must commit as one
		// transaction. Unrelated projects must survive another download failing.
		bool related(const row& a, const row& b)
		{
			const auto linked = [](const tool& x, const tool& y)
			{
				if (manifest::conflicts(x, y)) return true;
				if (x.game_id != y.game_id) return false;
				if (x.id == y.id || std::ranges::contains(x.dependencies, y.id)
					|| std::ranges::contains(y.dependencies, x.id)) return true;
				return std::ranges::any_of(x.files, [&](const auto& f)
				{
					return f.packaged() && std::ranges::any_of(y.files, [&](const auto& g)
						{ return g.packaged() && manifest::same_path(f.package, g.package); });
				});
			};
			const auto& x = *a.info.def;
			const auto& y = *b.info.def;
			// A merged add-on's DLL can survive only in the removal list. Its
			// removal and any replacement plugin must succeed or roll back together.
			const auto has_plugin = [](const auto& files)
			{
				return std::ranges::any_of(files, [](const auto& f) { return f.kind == manifest::install_kind::plugin; });
			};
			return linked(x, y) || (has_plugin(a.obsolete) && has_plugin(y.files))
				|| (has_plugin(b.obsolete) && has_plugin(x.files)) || (a.previous && linked(*a.previous, y)) || (b.previous && linked(x, *b.previous))
				|| (a.previous && b.previous && linked(*a.previous, *b.previous))
				|| (x.game_id == y.game_id && (std::ranges::contains(a.aliases, b.selection)
					|| std::ranges::contains(b.aliases, a.selection)));
		}

		using batch = std::vector<size_t>;

		std::vector<batch> update_batches(const std::vector<row>& rows)
		{
			std::vector<batch> result;
			std::vector<bool> used(rows.size());
			for (size_t i = 0; i < rows.size(); ++i)
			{
				if (used[i]) continue;
				auto& group = result.emplace_back();
				group.push_back(i);
				used[i] = true;
				for (size_t j = 0; j < group.size(); ++j)
				{
					for (size_t k = i + 1; k < rows.size(); ++k)
					{
						if (!used[k] && related(rows[group[j]], rows[k]))
						{
							used[k] = true;
							group.push_back(k);
						}
					}
				}
			}
			std::ranges::stable_sort(result, {}, [&](const batch& group)
			{
				int rank = 2;
				for (const auto i : group)
				{
					const auto& p = *rows[i].info.def;
					if (p.mandatory) return 0;
					if (rows[i].info.affects_launch()) rank = 1;
				}
				return rank;
			});
			return result;
		}

		void apply_at_launch(snapshot& view, metadata& data, const fs::path& root,
			const overlay::progress& progress, const std::string& game)
		{
			const auto groups = update_batches(view.rows);
			auto rows = std::move(view.rows);
			manifest::catalog completed;
			for (const auto& group : groups)
			{
				if (progress.cancelled()) break;
				if (std::ranges::none_of(group, [&](size_t i)
				{
					const auto& item = rows[i];
					const auto& info = item.info;
					return (info.def->game_id == game && item.external_update())
						|| (info.wanted && (!info.installed || (info.def->game_id == game && info.outdated())))
						|| (!info.wanted && item.managed && info.installed);
				})) continue;

				// Never remove the working member of a group if its replacement
				// cannot be installed from the local cache.
				if (std::ranges::any_of(group, [&](size_t i)
					{ return rows[i].info.wanted && rows[i].info.status == state::unavailable; }))
				{
					continue;
				}
				view.rows.clear();
				for (const auto i : group)
				{
					auto& item = view.rows.emplace_back(rows[i]);
					if (item.info.def->game_id == game && item.external_update()) item.info.wanted = true;
				}
				// apply builds metadata before staging files. Discard its draft on
				// failure so the next successful commit cannot publish stale metadata.
				auto draft = data;
				try
				{
					if (!apply(view, draft, root, false, progress, game, nullptr, false)) continue;
					if (progress.cancelled()) break;
					data = std::move(draft);
					for (size_t j = 0; j < group.size(); ++j)
					{
						auto& item = view.rows[j];
						if (item.info.wanted && item.info.def->game_id == game && item.info.outdated() && !item.previous)
							completed.push_back(item.info.def);
						if (rows[group[j]].external_update()) item.info.wanted = false;
						rows[group[j]] = std::move(item);
					}
				}
				catch (const std::exception& e)
				{
					printf("Could not apply update group for %s: %s\n", rows[group.front()].info.def->id.c_str(), e.what());
				}
			}
			view.rows = std::move(rows);
			if (!completed.empty())
				manifest_install::release_packages(completed, view.projects, directory() / "files");
		}

		// Unlock whole sets of related choices together. Plugins can conflict even
		// across games, so they also need the catalogs still in flight.
		void block_related_rows(std::vector<row>& rows, const bool waiting_for_catalogs)
		{
			std::vector<const tool*> blocked;
			for (auto& item : rows)
			{
				const auto& p = *item.info.def;
				if (waiting_for_catalogs && std::ranges::any_of(p.files, [](const auto& f)
					{ return f.kind == manifest::install_kind::plugin; })) item.info.status = state::loading;
				if (item.info.status == state::loading) blocked.push_back(&p);
			}
			while (!blocked.empty())
			{
				const auto& other = *blocked.back();
				blocked.pop_back();
				for (auto& item : rows)
				{
					if (item.info.status == state::loading) continue;
					const auto& p = *item.info.def;
					if (manifest::conflicts(p, other) || (p.game_id == other.game_id &&
						(std::ranges::contains(p.dependencies, other.id) || std::ranges::contains(other.dependencies, p.id))))
					{
						item.info.status = state::loading;
						blocked.push_back(&p);
					}
				}
			}
		}

		// A click on a script should not verify every installed map. Keep independent
		// packages out of this transaction entirely, including their defaults. Their
		// displayed rows are restored afterwards and never authorize file changes.
		void separate_packages(snapshot& part, metadata& records, std::vector<row>& untouched,
			std::span<const row> previous, const tool_info* clicked, const config::tool_selections& selection, const fs::path& root)
		{
			std::unordered_set<std::string> keep;
			std::map<std::string, std::vector<row>> candidates;
			for (const auto& p : part.projects)
			{
				if ((clicked && p->id == clicked->def->id) || p->files.empty() || !p->dependencies.empty() || !p->conflicts.empty()
					|| !std::ranges::all_of(p->files, &manifest::file::packaged))
				{
					keep.insert(p->id);
					continue;
				}
				const auto old = std::ranges::find_if(previous, [&](const row& item)
				{
					return item.info.def->game_id == p->game_id && item.selection == p->selection_key();
				});
				const auto profile = std::ranges::find(selection, p->game_id, &config::tool_selection::game_id);
				const bool wanted = profile != selection.end() && std::ranges::contains(profile->ids, p->selection_key());
				// Don't reread a multi-GB map at Play just to discover that its
				// replacement is still downloading. Only completed files are published.
				const bool waiting = old != previous.end() && old->info.status == state::update_available
					&& (clicked || std::ranges::any_of(old->pending_files, [&](size_t i)
						{ return !manifest_install::prepared(old->info.def->files.at(i), directory() / "files"); }));
				const bool checking = clicked && old != previous.end() && old->info.status == state::loading;
				const auto present_on_disk = [&]
				{
					std::set<fs::path, manifest::path_less> used;
					return std::ranges::all_of(p->files, [&](const auto& f)
					{
						if (f.packaged() && f.archive)
						{
							for (const auto& path : package_candidates(part, root, f))
							{
								if (!used.contains(path) && fs::is_regular_file(path))
								{
									used.insert(path);
									return true;
								}
							}
							return false;
						}
						return fs::is_regular_file(manifest::destination(root, f));
					});
				};
				const bool unchanged = old != previous.end() && (old->info.status == state::ready || waiting)
					&& old->info.wanted == wanted && (wanted ? old->info.installed && (waiting || present_on_disk()) : !old->managed);
				// At Play avoid rereading an independent large package when no
				// replacement is known and every required member is still present.
				const bool cold = !clicked && (old == previous.end() || old->info.status == state::loading);
				const auto settled = [&]
				{
					if (!wanted)
						return !records.configured.contains(p->selection_key()) && std::ranges::none_of(records.replacements,
							[&](const auto& link) { return link.to == p->selection_key(); });
					const auto& packages = checks.at(p->game_id).packages;
					const auto match = packages.find(p->id);
					return (match == packages.end() || !std::ranges::any_of(match->second.results, &manifest::update::available))
						&& present_on_disk();
				};
				if ((cold ? !settled() : ((!checking && !unchanged) || old->info.def->json != p->json))
					|| (!clicked && std::ranges::any_of(checks.at(p->game_id).loose.results, [&](const auto& update)
						{ return update.available && update.target == p->id; }))
					|| std::ranges::any_of(part.projects, [&](const auto& other)
					{
						if (other->id == p->id) return false;
						if (std::ranges::contains(other->dependencies, p->id) || std::ranges::contains(other->conflicts, p->id))
							return true;
						return std::ranges::any_of(other->files, [&](const auto& f)
						{
							return f.packaged() && std::ranges::any_of(p->files, [&](const auto& own)
								{ return manifest::same_path(f.package, own.package); });
						});
					}))
				{
					keep.insert(p->id);
					continue;
				}
				if (cold)
					candidates[p->id].push_back({ { p, state::loading }, p->selection_key() });
				else
					candidates[p->id].emplace_back(*old).info.def = p;
			}
			std::unordered_set<std::string> omitted;
			for (auto& [id, rows] : candidates)
			{
				if (keep.contains(id)) continue;
				for (auto& item : rows)
				{
					omitted.insert(item.selection);
					untouched.push_back(std::move(item));
				}
			}
			std::erase_if(records.definitions, [&](const auto& entry) { return omitted.contains(entry.selection); });
			std::erase_if(part.projects, [&](const auto& p) { return omitted.contains(p->selection_key()); });
		}

		enum class operation { normal, refresh, reload, shortcut, launch, uninstall };

		std::vector<std::vector<manifest::file>> prepare_downloads(snapshot& view, const fs::path& root,
			const std::string& update_game, const operation mode)
		{
			std::vector<std::vector<manifest::file>> batches;
			for (const auto& group : update_batches(view.rows))
			{
				std::vector<manifest::file> downloads;
				for (const auto i : group)
				{
					auto& item = view.rows[i];
					const auto& info = item.info;
					if (view.messages.contains(info.def->game_id) || (mode == operation::shortcut && info.def->game_id != update_game)) continue;
					if ((!info.wanted && !item.external_update()) || info.needs_choice || info.status == state::unavailable
						|| (info.status != state::update_available && !(mode == operation::shortcut && !info.installed))) continue;
					for (size_t j = 0; j < info.def->files.size(); ++j)
					{
						const auto& f = info.def->files[j];
						if ((f.packaged() && f.archive) || !observed_match(view, installed_path(view, root, f), f))
						{
							item.pending_files.push_back(j);
							downloads.push_back(f);
						}
					}
				}
				if (!downloads.empty()) batches.push_back(std::move(downloads));
			}
			return batches;
		}

		void publish_launch_updates(const std::shared_ptr<const snapshot>& previous, snapshot& view,
			const fs::path& root, const overlay::progress& progress)
		{
			// Preserve the online catalog and warnings, but reflect profile changes
			// even when automatic updates are disabled or another launcher changed files.
			if (!previous || previous->root != root || launcher::get()->headless_ || progress.cancelled()) return;
			auto refreshed = std::make_shared<snapshot>(*previous);
			refreshed->observed = std::move(view.observed);
			refreshed->script_copies = std::move(view.script_copies);
			refreshed->metadata_time = metadata_time(root);
			refreshed->selected.clear();
			for (auto& item : refreshed->rows)
			{
				const auto updated = std::ranges::find_if(view.rows, [&](const row& candidate)
				{
					return candidate.selection == item.selection && candidate.info.def->game_id == item.info.def->game_id
						&& candidate.info.def->json == item.info.def->json;
				});
				if (updated != view.rows.end())
				{
					const auto project = item.info.def;
					const auto status = item.info.status;
					item = *updated;
					item.info.def = project;
					if (item.info.status == state::unavailable && !project->unavailable)
						item.info.status = status == state::loading ? state::ready : status;
					inspect(item, *refreshed, root, true);
				}
				if (item.info.wanted) refreshed->selected.push_back(item.info.def);
			}
			check_dependencies(*refreshed);
			refreshed->finish_scan();
			current.store(std::move(refreshed));
		}

		std::string run(const config::user_config& settings, const bool online, const overlay::progress& progress,
			const std::string& update_game, const tool_info* clicked = nullptr, const operation mode = operation::normal)
		{
			const bool launching = mode == operation::launch;
			const bool reload = mode == operation::reload;
			std::optional<install_review> review;
			if (clicked && mode == operation::normal) review.emplace(settings, *clicked->def);
			const auto previous = current.load();
			const bool preview = mode == operation::refresh || reload;
			auto view = std::make_shared<snapshot>();
			std::vector<row> untouched;
			std::string warning;
			std::unique_ptr<utils::io::file_lock> lock;
			const auto cancelled = [&]
			{
				if (!progress.cancelled()) return false;
				// Preserve usable partial rows. Superseded scans must never publish over a newer transaction.
				if (preview) interrupted = true;
				return true;
			};
			try
			{
				if (const auto* error = utils::plutonium::install_path_error(settings))
				{
					throw std::runtime_error(error);
				}
				const auto root = utils::plutonium::get_install_path(settings);
				view->root = root;
				const bool started_in_game = utils::plutonium::game_running(root);
				const auto deadline = clock::now() + 100ms;
				lock = std::make_unique<utils::io::file_lock>(profiles::data_directory() / "tool-files.lock",
					localization::c_str(localization::entry::tools_lock_name), [&]
				{
					if (launching) return clock::now() < deadline && !progress.cancelled();
					return progress(localization::c_str(localization::entry::tools_status_waiting_other_launcher), -1.0f);
				}, launching ? 5 : 250);
				if (!launching) progress(localization::c_str(localization::entry::patches_task_load), -1.0f);
				if (preview || mode == operation::shortcut)
					manifest_install::cleanup_interrupted(root, directory() / "files");
				auto data = read_metadata(metadata_path(root));
				view->metadata_time = metadata_time(root);
				const bool same_metadata = previous && previous->root == root && view->metadata_time
					&& previous->metadata_time == view->metadata_time;
				config::tool_selections configured;
				try
				{
					for (const auto& profile : profiles::read_all_settings(!launching))
					{
						if (!profile.wanted_tools || utils::plutonium::get_install_path(profile) != root) continue;
						configured.insert(configured.end(), profile.wanted_tools->begin(), profile.wanted_tools->end());
					}
				}
				catch (const std::exception& e)
				{
					// Without other profiles we cannot distinguish an unmanaged
					// script from one explicitly disabled in this profile.
					if (launching) throw;
					printf("Could not read other profile selections: %s\n", e.what());
				}
				file_readers readers;
				std::map<std::string, std::future<std::string>> pending;
				for (const auto* game : launcher::get()->get_supported_games())
				{
					pending.emplace(game->id, request_catalog(*view, game->id, online, progress, data, reload));
				}
				// Start each game's installed-file check as soon as its catalog arrives.
				// A stalled request for another game must not hide an update before Play.
				std::mutex publication;
				std::map<std::string, snapshot> interim;
				bool changed = preview;
				std::map<std::string, std::future<std::pair<snapshot, cached_check>>> inspecting;
				while (!pending.empty() || !inspecting.empty())
				{
					if (cancelled())
					{
						// No worker writes shared state. Release the file lock before
						// joining any stalled HTTP requests so Play can use the disk cache.
						lock.reset();
						return {};
					}
					const auto ready = [](auto& entry)
					{
						return !entry.second.valid() || entry.second.wait_for(0ms) == std::future_status::ready;
					};
					if (auto it = std::ranges::find_if(pending, ready); it != pending.end())
					{
						const auto id = it->first;
						snapshot part;
						const bool requested = it->second.valid();
						load_catalog(part, id, online, it->second, root, data);
						if (!part.groups.contains(id)) view->refreshed_at.erase(id);
						else if (requested && part.confirmed.contains(id))
							view->refreshed_at[id] = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
						// A manual refresh must recheck installed files even if the catalog is unchanged.
						if (reload && part.confirmed.contains(id))
						{
							auto& check = checks.at(id);
							check.loose.expires = {};
							for (auto& [_, response] : check.packages) response.expires = {};
						}
						pending.erase(it);
						view->groups.insert(part.groups.begin(), part.groups.end());
						view->projects.insert(view->projects.end(), part.projects.begin(), part.projects.end());
						metadata records;
						const auto for_game = [&](const auto& record) { return record.game == id; };
						std::ranges::copy_if(data.definitions, std::back_inserter(records.definitions), for_game);
						std::ranges::copy_if(data.replacements, std::back_inserter(records.replacements), for_game);
						// A profile determines what to enable or disable. It never proves
						// that a release is on disk.
						// Carry a pending profile removal across read-only scans
						// while the game is open. The next scan still has to verify it.
						if (previous && previous->root == root)
							for (const auto& item : previous->rows)
								if (item.info.def->game_id == id && (item.info.wanted || (item.managed && item.info.installed)))
									records.configured.insert(item.selection);
						for (const auto& choice : configured)
							if (choice.game_id == id) records.configured.insert(choice.ids.begin(), choice.ids.end());
						const bool recent = same_metadata && clock::now() < previous->refresh;
						if (settings.wanted_tools && (launching || (clicked && recent && part.confirmed.contains(id)
							&& !previous->messages.contains(id))))
						{
							const auto prior = recent ? std::span<const row>(previous->rows) : std::span<const row>{};
							separate_packages(part, records, untouched, prior, clicked, *settings.wanted_tools, root);
						}
						inspecting.emplace(id, std::async(std::launch::async,
							[&, id, check = checks.at(id), part = std::move(part), records = std::move(records)]() mutable
						{
							std::function<void(snapshot)> publish;
							if (preview) publish = [&](snapshot partial)
							{
								const std::lock_guard guard(publication);
								interim.insert_or_assign(id, std::move(partial));
								changed = true;
							};
							build_rows(part, id, records, settings.wanted_tools.value_or(config::tool_selections{}),
								root, online, progress, launching, settings.quarantine_unknown_scripts, check, readers, publish,
								clicked && clicked->def->game_id == id ? clicked->def.get() : nullptr,
								!started_in_game && !clicked && settings.wanted_tools && !preview && mode != operation::shortcut
									&& !overlay::busy(overlay::task_slot::background));
							return std::pair{ std::move(part), std::move(check) };
						}));
					}
					else if (auto done = std::ranges::find_if(inspecting, ready); done != inspecting.end())
					{
						snapshot part;
						try
						{
							auto result = done->second.get();
							part = std::move(result.first);
							checks.at(done->first) = std::move(result.second);
						}
						catch (const std::exception& e)
						{
							// Invalid metadata must not hide another game's tools or
							// authorize deleting a file whose ownership we cannot verify.
							const auto& id = done->first;
							if (clicked && clicked->def->game_id == id) throw;
							printf("Could not inspect %s tools: %s\n", id.c_str(), e.what());
							view->messages[id] = localization::entry::patches_err_inventory_read;
							view->unresolved_plugin = true;
							view->refresh = clock::now() + 1min;
							inspecting.erase(done);
							continue;
						}
						view->unresolved_plugin |= part.unresolved_plugin;
						inspecting.erase(done);
						view->observed.merge(part.observed);
						view->nested.merge(part.nested);
						view->messages.merge(part.messages);
						view->confirmed.merge(part.confirmed);
						view->script_checks.merge(part.script_checks);
						view->script_copies.merge(part.script_copies);
						view->refresh = std::min(view->refresh, part.refresh);
						std::ranges::move(part.selected, std::back_inserter(view->selected));
						std::ranges::move(part.rows, std::back_inserter(view->rows));
					}
					else
					{
						std::this_thread::sleep_for(5ms);
						const std::lock_guard guard(publication);
						if (!changed) continue;
					}
					if (preview)
					{
						auto partial = std::make_shared<snapshot>(*view);
						partial->finish_scan();
						{
							const std::lock_guard guard(publication);
							changed = false;
							for (const auto& [id, state] : interim)
							{
								if (!inspecting.contains(id)) continue;
								partial->rows.insert(partial->rows.end(), state.rows.begin(), state.rows.end());
								partial->selected.insert(partial->selected.end(), state.selected.begin(), state.selected.end());
								partial->script_checks.insert(state.script_checks.begin(), state.script_checks.end());
								partial->messages.insert(state.messages.begin(), state.messages.end());
							}
							for (const auto& p : partial->projects)
							{
								if (inspecting.contains(p->game_id) && !interim.contains(p->game_id))
									partial->rows.push_back({ { p, state::loading }, p->selection_key() });
							}
						}
						if (previous)
						{
							for (const auto& item : previous->rows)
							{
								const auto& p = item.info.def;
								if (pending.contains(p->game_id))
									partial->rows.push_back({ { p, state::loading }, p->selection_key() });
							}
						}
						block_related_rows(partial->rows, !pending.empty());
						current.store(std::move(partial));
					}
				}
				// Keep manual retry immediate. Avoid rereading installed maps every
				// minute when the service stays unreachable.
				if (mode == operation::refresh && previous && previous->root == root
					&& !previous->messages.empty() && !view->messages.empty())
					view->refresh = clock::now() + 5min;
				// Reading catalogs can overlap the client updater. File changes cannot.
				while (mode == operation::refresh && overlay::busy(overlay::task_slot::background))
				{
					if (cancelled()) return {};
					std::this_thread::sleep_for(10ms);
				}
				if (mode == operation::refresh && updater::pluto::needs_recovery()) return {};
				if (cancelled())
				{
					return {};
				}
				// A scan started during play stays read-only even if the game exits
				// while B2 is responding. Only a fresh launch may apply prepared updates.
				const bool defer = started_in_game || utils::plutonium::game_running(root);
				bool applied = false;
				if (!defer && !reload && mode != operation::shortcut && settings.wanted_tools && (!online || clicked || view->messages.empty()))
				{
					if (launching)
					{
						apply_at_launch(*view, data, root, progress, update_game);
					}
					else
					{
						applied = apply(*view, data, root, online, progress, update_game, clicked,
							mode == operation::uninstall, review ? &*review : nullptr);
					}
				}
				// The draft reflects the proposed selection. Never publish it after cancellation.
				if (review && !review->saved) return {};
				if (launching)
				{
					publish_launch_updates(previous, *view, root, progress);
					return {};
				}
				if (cancelled()) return {};
				view->metadata_time = metadata_time(root);
				if (applied)
				{
					for (auto& item : view->rows) inspect(item, *view, root, online);
				}
				if (preview && online && view->messages.empty() && view->confirmed.size() == launcher::get()->get_supported_games().size())
				{
					try { manifest_install::prune_cache(view->projects, directory() / "files"); }
					catch (const std::exception& e) { printf("Could not prune patch downloads: %s\n", e.what()); }
				}
				if ((preview || mode == operation::shortcut) && online && settings.auto_patch_updates
					&& (!defer || settings.allow_background_updates()))
				{
					const auto cache = directory() / "files";
					auto batches = prepare_downloads(*view, root, update_game, mode);
					view->finish_scan();
					current.store(view);
					// Only atomic cache publication follows. A player can launch with
					// completed patches even while another transfer is winding down.
					lock.reset();
					prefetching = true;
					const auto done = utils::finally([] { prefetching = false; });
					// Only the serialized patches task touches this list. Don't repeatedly
					// download a multi-GB archive rejected after a complete transfer.
					// Manual refresh or a change to the requested files permits a retry.
					static std::vector<std::vector<manifest::file>> rejected;
					if (reload) rejected.clear();
					else std::erase_if(rejected, [&](const auto& group) { return !std::ranges::contains(batches, group); });
					for (auto& downloads : batches)
					{
						if (progress.cancelled()) break;
						if (std::ranges::contains(rejected, downloads)) continue;
						try { manifest_install::prefetch(downloads, cache, progress); }
						catch (const utils::manifest_archive::validation_error& e)
						{
							if (progress.cancelled()) break;
							printf("Rejected patch archive: %s\n", e.what());
							rejected.push_back(std::move(downloads));
						}
						catch (const std::exception& e)
						{
							if (!progress.cancelled()) printf("Could not cache patch update: %s\n", e.what());
						}
					}
					return {};
				}
			}
			catch (const std::exception& e)
			{
				if (cancelled()) return {};
				warning = std::format("{}: {}", localization::get(localization::entry::tools_err_could_not_apply_profile), e.what());
				printf("%s\n", warning.c_str());
				if (launching) return {};
				if ((mode == operation::normal || mode == operation::uninstall) && !launcher::get()->headless_ && !progress.cancelled())
				{
					progress(warning, -1.0f);
					progress.wait(4.0f);
				}
				view->refresh = clock::now() + 1min;
			}
			if (review && !review->saved) return warning;
			if (!untouched.empty())
			{
				std::map<project_ptr, size_t> order;
				for (size_t i = 0; i < view->projects.size(); ++i) order.emplace(view->projects[i], i);
				for (auto& item : untouched)
				{
					if (item.info.wanted) view->selected.push_back(item.info.def);
					view->rows.push_back(std::move(item));
				}
				std::ranges::stable_sort(view->rows, {}, [&](const row& item)
				{
					const auto it = order.find(item.info.def);
					return it == order.end() ? SIZE_MAX : it->second;
				});
			}
			view->finish_scan();
			current.store(std::move(view));
			return warning;
		}
	}

	bool migrate_selection(config::user_config& settings)
	{
		if (settings.wanted_tools || utils::plutonium::install_path_error(settings))
		{
			return false;
		}
		const auto root = utils::plutonium::get_install_path(settings);
		auto& selection = settings.wanted_tools.emplace();
		for (const auto& entry : legacy_paths)
		{
			std::error_code ec;
			const auto file = fs::path(entry.path);
			const auto game = entry.key.substr(0, 2);
			if (fs::is_regular_file(root / file, ec) || (file.extension() == ".gsc"
				&& fs::is_regular_file(root / manifest::gsc_folder(game, script_tree::legacy) / file.filename(), ec)))
			{
				ids(selection, game).push_back(entry.key);
			}
		}
		return true;
	}

	std::string reconcile(const config::user_config& settings, const bool online, const overlay::progress& progress,
		const std::string& update_game)
	{
		return run(settings, online, progress, update_game);
	}

	void queue_reconcile()
	{
		queued = true;
	}

	// UI only. File operations always take a fresh process snapshot instead.
	bool game_running()
	{
		static clock::time_point next;
		static std::string last_folder;
		static bool active = false;
		if (last_folder != config::info.plutonium_install_path || clock::now() >= next)
		{
			last_folder = config::info.plutonium_install_path;
			active = !utils::plutonium::install_path_error()
				&& utils::plutonium::game_running(utils::plutonium::get_install_path());
			next = clock::now() + 1s;
		}
		return active;
	}

	void update_download_settings(const bool automatic_changed)
	{
		// Changing launch preferences while idle needn't rehash the catalog.
		const bool playing = game_running();
		if (!automatic_changed && !playing) return;
		if (config::info.auto_patch_updates && (!playing || config::info.allow_background_updates()))
			queue_reconcile();
		else if (overlay::busy(overlay::task_slot::patches))
			overlay::cancel(overlay::task_slot::patches);
	}

	std::optional<std::chrono::sys_seconds> last_catalog_refresh(const std::string& game_id)
	{
		if (const auto view = current.load())
		{
			const auto it = view->refreshed_at.find(game_id);
			if (it != view->refreshed_at.end()) return it->second;
		}
		return {};
	}

	bool can_refresh_catalog()
	{
		return launcher::get()->online_ && !busy() && !updater::pluto::needs_recovery()
			&& !utils::plutonium::install_path_error();
	}

	void refresh_catalog()
	{
		if (!can_refresh_catalog()) return;
		overlay::run_task(localization::c_str(localization::entry::patches_task_refresh), [settings = config::info](const overlay::progress& progress)
		{
			run(settings, true, progress, {}, nullptr, operation::reload);
		}, { .slot = overlay::task_slot::patches });
	}

	void warm_shortcut(const config::user_config& settings, const std::string& game)
	{
		if (!settings.quarantine_unknown_scripts && !settings.auto_patch_updates) return;
		// Overlap optional metadata and payloads with client startup. Never write game files here.
		overlay::run_task(localization::c_str(localization::entry::patches_task_check), [settings, game](const overlay::progress& progress)
		{
			run(settings, true, progress, game, nullptr, operation::shortcut);
		}, { .slot = overlay::task_slot::patches });
	}

	bool prepare_launch(const config::user_config& settings, const overlay::progress& progress, const std::string& game)
	{
		// Never contact B2 or a download host on the path to Play.
		const bool busy = overlay::busy(overlay::task_slot::patches);
		// Only an opted-in, cache-only worker may outlive Play.
		if (busy && (!prefetching.load() || !settings.allow_background_updates()))
		{
			overlay::cancel(overlay::task_slot::patches);
			manifest_install::wait_for_commit();
		}
		if (!utils::plutonium::install_path_error(settings) && utils::plutonium::game_running(utils::plutonium::get_install_path(settings)))
			return !settings.quarantine_unknown_scripts || game.empty();
		const auto view = current.load();
		// Profile choices describe intent. Re-read scripts and plugins even when
		// a previous reconcile succeeded: files can change outside the launcher.
		if (settings.wanted_tools)
			run(settings, false, progress, settings.auto_patch_updates ? game : std::string{}, nullptr, operation::launch);
		if (!settings.quarantine_unknown_scripts || game.empty()) return true;
		if (!view || view->messages.contains(game) || !view->script_checks.contains(game) || clock::now() >= view->refresh)
		{
			return quarantine::apply(settings, game, progress, {}, {});
		}
		return quarantine::apply(settings, game, progress, view->script_checks.at(game), view->projects);
	}

	void run_queued()
	{
		// Also notice a game started outside this launcher mid-download.
		if (prefetching.load() && !config::info.allow_background_updates() && game_running())
			overlay::cancel(overlay::task_slot::patches);
		const auto view = current.load();
		if ((!queued && !interrupted && view && (!launcher::get()->online_ || clock::now() < view->refresh))
			|| overlay::busy() || overlay::busy(overlay::task_slot::patches)
			|| utils::plutonium::install_path_error() || updater::pluto::needs_recovery())
		{
			return;
		}
		if (!queued && !config::info.allow_background_updates() && game_running()) return;
		queued = false;
		interrupted = false;
		if (migrate_selection(config::info) && !config::save())
		{
			config::info.wanted_tools.reset();
		}
		overlay::run_task(localization::c_str(localization::entry::patches_task_check), [settings = config::info, online = launcher::get()->online_]
			(const overlay::progress& progress)
		{
			run(settings, online, progress, {}, nullptr, operation::refresh);
		}, { .slot = overlay::task_slot::patches });
	}

	catalog_state catalog_status(const std::string& game_id)
	{
		if (utils::plutonium::install_path_error()) return catalog_state::ready;
		if (updater::pluto::needs_recovery() && !overlay::busy(overlay::task_slot::background)) return catalog_state::ready;
		const auto view = current.load();
		if (view && view->groups.contains(game_id)) return catalog_state::ready;
		if (!view || overlay::busy(overlay::task_slot::patches)) return catalog_state::loading;
		return catalog_state::unavailable;
	}

	std::vector<tool_info> get_tools(const std::string& game_id)
	{
		std::vector<tool_info> result;
		if (const auto view = current.load(); view && !utils::plutonium::install_path_error())
		{
			for (const auto& item : view->rows)
			{
				if (item.info.def->game_id == game_id)
				{
					result.push_back(item.info);
				}
			}
		}
		return result;
	}

	bool has_patch_update(const std::string& game_id)
	{
		const auto view = current.load();
		return view && std::ranges::any_of(view->rows, [&](const row& item)
		{
			return item.info.def->game_id == game_id && item.info.affects_launch() && item.info.outdated();
		});
	}

	std::string catalog_message(const std::string& game_id)
	{
		if (utils::plutonium::install_path_error()) return localization::c_str(localization::entry::patches_folder);
		if (updater::pluto::needs_recovery() && !overlay::busy(overlay::task_slot::background))
		{
			return localization::c_str(localization::entry::patches_recovery);
		}
		const auto view = current.load();
		if (!view)
		{
			return localization::c_str(localization::entry::patches_task_load);
		}
		const auto it = view->messages.find(game_id);
		if (it != view->messages.end())
		{
			return localization::c_str(it->second);
		}
		return std::ranges::none_of(view->rows, [&](const row& item) { return item.info.def->game_id == game_id; })
			? localization::c_str(localization::entry::patches_empty) : "";
	}

	void set_wanted(const tool& t, const bool wanted)
	{
		const auto view = current.load();
		if (!view || overlay::busy() || overlay::busy(overlay::task_slot::background) || updater::pluto::needs_recovery() || utils::plutonium::install_path_error())
		{
			return;
		}
		if (utils::plutonium::game_running(utils::plutonium::get_install_path())) return;
		const auto clicked = std::ranges::find_if(view->rows, [&](const row& item) { return item.info.def.get() == &t; });
		if (clicked == view->rows.end() || clicked->info.status == state::loading
			|| (clicked->info.status == state::unavailable && (wanted || t.addon_for.empty() || !clicked->info.installed))
			|| (wanted && clicked->info.status == state::delisted))
		{
			return;
		}
		auto selection = config::info.wanted_tools.value_or(config::tool_selections{});
		try
		{
			const auto add = wanted ? manifest::resolve(view->projects, t, view->selected) : manifest::catalog{};
			const bool cancelling = !wanted && clicked->info.wanted && !clicked->info.installed;
			for (const auto& item : view->rows)
			{
				if (item.info.status == state::loading) continue;
				const auto& p = *item.info.def;
				const bool remove_addon = !wanted && p.game_id == t.game_id && p.addon_for == t.id;
				if (&p != &t && !remove_addon && (clicked->info.status == state::delisted || item.info.status == state::delisted))
				{
					continue;
				}
				// A failed replacement leaves its predecessor on disk. Cancelling the
				// download must not turn that into an uninstall of the working patch.
				const bool keep = cancelling && item.managed && item.info.installed && !item.info.wanted
					&& manifest::conflicts(p, t);
				// A legacy profile can contain just the add-on. Preserve its installed parent on removal.
				const bool keep_parent = !wanted && t.addon_for == p.id && p.game_id == t.game_id && item.info.installed;
				const bool select = keep || keep_parent || std::ranges::contains(add, item.info.def);
				if (!select && !item.info.wanted && &p != &t && !remove_addon)
				{
					continue;
				}
				bool remove = (&p == &t && !wanted) || remove_addon;
				if (!select && item.info.status != state::unavailable && item.info.status != state::delisted)
				{
					for (const auto& dependency : manifest::resolve(view->projects, p, view->selected))
					{
						remove |= (!wanted && dependency.get() == &t) || std::ranges::any_of(add, [&](const auto& candidate)
						{
							return manifest::conflicts(*dependency, *candidate);
						});
					}
				}
				if (remove || select)
				{
					auto& keys = ids(selection, p.game_id);
					std::erase_if(keys, [&](const auto& key) { return std::ranges::contains(item.aliases, key); });
					std::erase(keys, item.selection);
					if (select)
					{
						keys.push_back(item.selection);
					}
				}
			}
		}
		catch (const std::exception& e)
		{
			// A partial catalog can lose the selected variant of a dependency.
			printf("Could not resolve %s: %s\n", t.id.c_str(), e.what());
			queue_reconcile();
			return;
		}
		auto settings = config::info;
		settings.wanted_tools = std::move(selection);
		// Uninstalls are explicit. Install selections stay provisional until the plan is known.
		const bool saved = wanted || save_selection(settings.wanted_tools);
		overlay::run_task(localization::c_str(localization::entry::tools_task_applying),
			[action = clicked->info, settings = std::move(settings), online = launcher::get()->online_, saved, wanted,
				error = config::save_error()](const overlay::progress& progress)
		{
			if (!saved)
			{
				progress(localization::format(localization::entry::tools_err_save_profile_tools_detail, error), -1.0f);
				progress.wait(4.0f);
				return;
			}
			// A check in progress still has the old selection. Stop its remaining
			// reads and prefetch before revalidating the new one under tool-files.lock.
			if (overlay::busy(overlay::task_slot::patches)) overlay::cancel(overlay::task_slot::patches);
			run(settings, online, progress, {}, &action, wanted ? operation::normal : operation::uninstall);
		});
	}
}
#endif
