#include <std_include.hpp>

#include "bootstrapper.hpp"
#include "localization.hpp"
#include "updater.hpp"
#ifdef CPL_MANIFEST_TOOLS
#include "manifest_install.hpp"
#endif

#include <ui/overlay.hpp>
#include <utils/finally.hpp>
#include <utils/http.hpp>
#include <utils/sha1.hpp>
#include <utils/plutonium.hpp>
#include <version.hpp>

#include <charconv>

#define PLUTO_UPDATER_URL "https://cdn.plutoniummod.com/updater/oldstable/info.json"
#define B2_UPDATER_URL "https://b2.wtf/api/pluto-oldstable/launcher/" GIT_REVISION_STR

#undef GetObject

namespace updater
{
	namespace
	{
		bool report(const progress_callback& progress, const std::string& status, const float fraction)
		{
			return !progress || progress(status, fraction);
		}

		utils::http::progress_callback unknown_length(const progress_callback& progress, const std::string& status)
		{
			return [&progress, status](uint64_t, uint64_t)
			{
				return report(progress, status, -1.0f);
			};
		}

		std::filesystem::path with_suffix(std::filesystem::path path, const char* suffix)
		{
			path += suffix;
			return path;
		}

		bool verify_file(const std::filesystem::path& path, const std::string& expected_hash)
		{
			std::error_code ec;
			const auto exists = std::filesystem::exists(path, ec);

			if (ec)
			{
				printf("updater: could not stat \"%ls\": %s\n",
					path.c_str(), ec.message().c_str());
				return false;
			}

			if (!exists)
			{
				printf("updater: missing on disk: \"%ls\"\n", path.c_str());
				return false;
			}

			std::string actual_hash;

			try
			{
				actual_hash = SHA1::from_file(path);
			}
			catch (const std::exception& e)
			{
				// file locked by another process / no permission / read error
				printf("updater: could not hash \"%ls\": %s\n", path.c_str(), e.what());
				throw;
			}

			if (actual_hash != expected_hash)
			{
				printf("updater: hash mismatch: \"%ls\" (local %s, expected %s)\n",
					path.c_str(), actual_hash.c_str(), expected_hash.c_str());
				return false;
			}

			return true;
		}
	}

	namespace pluto
	{
		namespace
		{
			std::atomic<bool> update_failed{ false };
			std::atomic<bool> recovery_required{ false };
			std::atomic<unsigned int> installed_revision{ 0 };
#ifdef CPL_MANIFEST_TOOLS
			std::atomic<std::shared_ptr<const verified_install>> verified;
			std::atomic<bool> deferred_for_game{ false };
#endif

			// remembered next to the install so it still shows when offline
			std::filesystem::path revision_path(const std::filesystem::path& base_path)
			{
				return base_path / ".launcher-pluto-revision";
			}

			void load_revision(const std::filesystem::path& base_path)
			{
				unsigned int value = 0;
				std::string data;
				if (utils::io::read_file(revision_path(base_path).wstring(), &data))
				{
					std::from_chars(data.data(), data.data() + data.size(), value);
				}

				installed_revision = value;
			}

			void save_revision(const std::filesystem::path& base_path, const unsigned int value)
			{
				installed_revision = value;
				utils::io::write_file(revision_path(base_path).wstring(), std::to_string(value));
			}

			bool valid_update_path(const std::string& name)
			{
				if (name.empty() || name.starts_with('.') || name.find_first_of("\\:") != std::string::npos)
				{
					return false;
				}

				const std::filesystem::path path(name);
				return !path.has_root_path() && std::ranges::all_of(path, [](const auto& part)
				{
					const auto& value = part.native();
					return !value.empty() && value.back() != L'.' && value.back() != L' ';
				});
			}

			void move_file(const std::filesystem::path& source, const std::filesystem::path& target)
			{
				if (!MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
				{
					const auto error = GetLastError();
					throw std::runtime_error(localization::format(localization::entry::updater_err_replace_file,
						utils::io::path_to_utf8(target), error));
				}
			}

			std::vector<std::filesystem::path> journal_entries(const std::filesystem::path& directory)
			{
				std::vector<std::filesystem::path> entries{};

				if (std::filesystem::exists(directory))
				{
					for (const auto& entry : std::filesystem::recursive_directory_iterator(directory))
					{
						if (!entry.is_directory())
						{
							entries.push_back(entry.path());
						}
					}
				}

				return entries;
			}

			bool recover_install(const std::filesystem::path& base, const std::filesystem::path& transaction)
			{
				const auto marker = transaction / "installing";
#ifdef CPL_MANIFEST_TOOLS
				// Cancellation and errors can also leave a live journal. Serialize
				// every recovery with launches and patch commits, including retries.
				const auto launch_lock = utils::plutonium::lock_game_files();
				if (utils::plutonium::game_running(base))
				{
					recovery_required = std::filesystem::exists(marker);
					deferred_for_game = true;
					return false;
				}
#endif
				if (std::filesystem::exists(marker))
				{
					const auto backup = transaction / "backup";
					const auto added = transaction / "added";

					// Restoring consumes each backup, so recovery can resume after another interruption.
					for (const auto& file : journal_entries(backup))
					{
						move_file(file, base / file.lexically_relative(backup));
					}

					for (const auto& file : journal_entries(added))
					{
						std::filesystem::remove(base / file.lexically_relative(added));
					}

					std::filesystem::remove(marker);
				}

				recovery_required = false;
				std::filesystem::remove_all(transaction);
				return true;
			}

			bool install(const std::filesystem::path& base, const std::filesystem::path& transaction,
				const std::vector<const file_info*>& files, const progress_callback& progress)
			{
				const auto marker = transaction / "installing";
				std::filesystem::create_directory(marker);
				recovery_required = true;

				for (size_t i = 0; i < files.size(); ++i)
				{
					if (!report(progress,
						localization::format(localization::entry::updater_status_installing_pluto, i + 1, files.size()),
						static_cast<float>(i) / static_cast<float>(files.size())))
					{
						return false;
					}

					utils::plutonium::require_install_path();
					const auto& name = files[i]->name;
					const auto destination = base / name;
					std::filesystem::create_directories(destination.parent_path());
					if (std::filesystem::exists(destination))
					{
						const auto backup = transaction / "backup" / name;
						std::filesystem::create_directories(backup.parent_path());
						move_file(destination, backup);
					}
					else
					{
						const auto record = transaction / "added" / name;
						std::filesystem::create_directories(record.parent_path());
						std::ofstream entry(record, std::ios::binary);
						entry.close();

						if (!entry)
						{
							throw std::runtime_error(localization::format(localization::entry::updater_err_record_file, name));
						}
					}

					move_file(transaction / "staged" / name, destination);
				}

				// Removing this marker commits the whole update. Keep the backups until then.
				std::filesystem::remove(marker);
				recovery_required = false;
				return true;
			}
		}

		bool should_ignore(const std::string& name)
		{
			// iw5 files
			if (name.starts_with("storage/iw5")
				|| name.starts_with("storage/demonware/18409")
				|| name == "games/iw5mp.exe"
				|| name == "games/iw5sp.exe")
			{
				return true;
			}

			// mp files
			if (name == "games/t4mp.exe"
				|| name == "games/t5mp.exe"
				|| name == "games/t6mp.exe")
			{
				return true;
			}

			// old launcher files
			if (name.starts_with("launcher/")
				|| name == "bin/plutonium-launcher-win32.exe"
				|| name == "bin/steam_api64.dll"
				|| name == "bin/AppCore.dll"
				|| name == "bin/WebCore.dll"
				|| name == "bin/VibeCheck.exe"
				|| name == "bin/Ultralight.dll"
				|| name == "bin/UltralightCore.dll")
			{
				return true;
			}

			return false;
		}

		pluto_cdn_info parse_cdn_info(const std::string& data)
		{
			rapidjson::Document doc;
			doc.Parse(data.c_str());

			if (doc.HasParseError())
			{
				printf("updater: cdn json parse error (code %d) at offset %zu\n",
					static_cast<int>(doc.GetParseError()), doc.GetErrorOffset());
				printf("updater: response started with: %.200s\n", data.c_str());
				throw std::runtime_error(localization::c_str(localization::entry::updater_err_invalid_cdn_json));
			}

			if (!doc.IsObject())
			{
				printf("updater: cdn json is not an object, response started with: %.200s\n", data.c_str());
				throw std::runtime_error(localization::c_str(localization::entry::updater_err_not_object));
			}

			// rapidjson asserts/crashes on missing keys, so check them and say which one is bad
			const auto require = [&](const rapidjson::Value& obj, const char* key, const char* type) -> const rapidjson::Value&
			{
				if (!obj.IsObject() || !obj.HasMember(key))
				{
					printf("updater: cdn json is missing \"%s\"\n", key);
					throw std::runtime_error(localization::format(localization::entry::updater_err_missing_key, key));
				}

				const auto& value = obj[key];
				const auto valid = !std::strcmp(type, "string") ? value.IsString()
					: !std::strcmp(type, "uint") ? value.IsUint()
					: value.IsArray();

				if (!valid)
				{
					printf("updater: cdn json \"%s\" has the wrong type (expected %s)\n", key, type);
					throw std::runtime_error(localization::format(localization::entry::updater_err_bad_key, key));
				}

				return value;
			};

			pluto_cdn_info info;
			info.product = require(doc, "product", "string").GetString();
			info.revision = require(doc, "revision", "uint").GetUint();
			info.base_url = require(doc, "baseUrl", "string").GetString();

			const auto& files = require(doc, "files", "array");

			std::size_t ignored = 0;

			for (const auto& f : files.GetArray())
			{
				file_info file;
				file.name = require(f, "name", "string").GetString();
				file.hash = require(f, "hash", "string").GetString();

				if (should_ignore(file.name))
				{
					printf("updater: ignoring %s\n", file.name.c_str());
					++ignored;
					continue;
				}

				if (!valid_update_path(file.name))
				{
					throw std::runtime_error(localization::format(localization::entry::updater_err_invalid_filename, file.name));
				}

				info.files.push_back(std::move(file));
			}

			printf("updater: cdn info: product \"%s\", revision %u, base url \"%s\"\n",
				info.product.c_str(), info.revision, info.base_url.c_str());
			printf("updater: cdn lists %zu files (%zu kept, %zu ignored)\n",
				static_cast<std::size_t>(files.Size()), info.files.size(), ignored);

			if (info.files.empty())
			{
				throw std::runtime_error(localization::c_str(localization::entry::updater_err_no_client_files));
			}

			if (info.base_url.empty())
			{
				throw std::runtime_error(localization::c_str(localization::entry::updater_err_no_download_url));
			}

			return info;
		}

		static void run_update(const std::filesystem::path& base_path, const std::filesystem::path& transaction,
			const progress_callback& progress, const std::chrono::steady_clock::time_point deadline)
		{
			const auto checking = std::string(localization::get(localization::entry::updater_status_checking_pluto));
			if (!report(progress, checking, -1.0f))
			{
				return;
			}

			utils::plutonium::require_install_path();
#ifdef CPL_MANIFEST_TOOLS
			{
				const auto launch_lock = utils::plutonium::lock_game_files();
				if (utils::plutonium::game_running(base_path))
				{
					deferred_for_game = true;
					return;
				}
				bootstrapper::restore_name();
			}
#else
			bootstrapper::restore_name();
#endif

			printf("updater: starting plutonium update check\n");
			printf("updater: base path: \"%ls\" (exists: %s)\n", base_path.c_str(),
				std::filesystem::exists(base_path) ? "yes" : "NO");
			printf("updater: info url: %s\n", PLUTO_UPDATER_URL);

			std::string remote_json;

			try
			{
				// Only bound the automatic metadata check for an existing installation.
				// A zero curl timeout means unlimited, even if recovery took the whole second.
				const auto timeout = deadline == std::chrono::steady_clock::time_point{} ? 0ms
					: std::max(1ms, std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()));
				remote_json = utils::http::http_get(PLUTO_UPDATER_URL, unknown_length(progress, checking), timeout);
			}
			catch (const std::exception& e)
			{
				printf("updater: failed to fetch update info: %s\n", e.what());
				throw;
			}
			catch (...)
			{
				printf("updater: failed to fetch update info (unknown exception)\n");
				throw;
			}

			printf("updater: received %zu bytes of update info\n", remote_json.size());

			if (remote_json.empty())
			{
				printf("updater: WARNING: empty response from cdn (offline? blocked? cdn down?)\n");
			}

			auto remote_info = pluto::parse_cdn_info(remote_json);

			printf("Searching \"%ws\" for updates...\n", base_path.c_str());

			// hashing every file takes a moment, so this part has its own progress
			std::vector<const file_info*> outdated;
			const auto total = remote_info.files.size();

			for (std::size_t i = 0; i < total; ++i)
			{
				const auto& file = remote_info.files[i];

				if (!report(progress,
					localization::format(localization::entry::updater_status_verifying_pluto, i + 1, total),
					static_cast<float>(i) / static_cast<float>(total)))
				{
					printf("updater: cancelled while verifying (at %s, file %zu/%zu)\n",
						file.name.c_str(), i + 1, remote_info.files.size());
					return;
				}

				if (!verify_file(base_path / file.name, file.hash))
				{
					outdated.push_back(&file);
				}
			}

			printf("updater: verified %zu files, %zu outdated/missing\n",
				remote_info.files.size(), outdated.size());

			for (std::size_t i = 0; i < outdated.size(); ++i)
			{
				const auto& file = *outdated[i];
				const auto status = localization::format(localization::entry::updater_status_downloading_pluto,
					i + 1, outdated.size());
				const auto url = remote_info.base_url + file.hash;
				const auto destination = base_path / file.name;
				const auto download = transaction / "staged" / file.name;

				printf("Updating \"%s\"\n", file.name.c_str());
				printf("updater: download %zu/%zu: %s -> \"%ls\"\n", i + 1, outdated.size(),
					url.c_str(), destination.c_str());

				// the bar covers all the files, each one fills its own share of it
				const auto file_progress = [&](const uint64_t now, const uint64_t size)
				{
					const auto fraction = size
						? (static_cast<float>(i) + static_cast<float>(now) / static_cast<float>(size))
							/ static_cast<float>(outdated.size())
						: -1.0f;
					return report(progress, status, fraction);
				};

				if (!file_progress(0, 0))
				{
					printf("updater: cancelled before downloading \"%s\"\n", file.name.c_str());
					return;
				}

				if (std::filesystem::exists(download))
				{
					throw std::runtime_error(localization::format(localization::entry::updater_err_duplicate_file, file.name));
				}
				utils::plutonium::require_install_path();
				utils::http::download_file(url, download, file_progress);

				if (!verify_file(download, file.hash))
				{
					throw std::runtime_error(localization::format(localization::entry::updater_err_download_verification, file.name));
				}
			}

			utils::plutonium::require_install_path();
#ifdef CPL_MANIFEST_TOOLS
			const auto launch_lock = utils::plutonium::lock_game_files();
			if (utils::plutonium::game_running(base_path))
			{
				deferred_for_game = true;
				return;
			}
#endif
			if (outdated.empty())
			{
				printf("No Plutonium updates found\n");
			}
			else
			{
				if (!install(base_path, transaction, outdated, progress)) return;
				printf("Plutonium update finished\n");
			}
			save_revision(base_path, remote_info.revision);
#ifdef CPL_MANIFEST_TOOLS
			// Publish only after all client files have been verified and committed.
			verified.store(std::make_shared<const verified_install>(base_path, std::move(remote_info)));
#endif
		}

#ifdef CPL_MANIFEST_TOOLS
		bool deferred()
		{
			return deferred_for_game;
		}

		std::shared_ptr<const verified_install> verified_client()
		{
			return verified.load();
		}
#endif

		unsigned int revision()
		{
			return installed_revision;
		}

		bool updating()
		{
			return overlay::busy(overlay::task_slot::background);
		}

		bool failed()
		{
			return update_failed;
		}

		bool needs_recovery()
		{
			return recovery_required;
		}

		void start(const bool blocking)
		{
			if (updating())
			{
				return;
			}

#ifdef CPL_MANIFEST_TOOLS
			deferred_for_game = false;
			verified.store(nullptr);
#endif
			update_failed = false;
			recovery_required = true;
			try
			{
				std::chrono::steady_clock::time_point deadline{};
#ifdef CPL_MANIFEST_TOOLS
				if (launcher::get()->checking_updates()) deadline = launcher::get()->play_after_;
#endif
				const auto work = [game = launcher::get()->current_game_, deadline](const overlay::progress& progress)
				{
					try
					{
						// the revision belongs to the previous folder until load_revision reads the new one
						installed_revision = 0;
						utils::plutonium::require_install_path();
						const auto base = utils::plutonium::get_install_path();
						const auto transaction = base / ".launcher-pluto-update";
						const auto lock_path = base / ".launcher-pluto-update.lock";
						if (config::info.plutonium_install_path.empty())
						{
							std::filesystem::create_directories(base);
						}
						const auto lock = CreateFileW(lock_path.c_str(), GENERIC_WRITE, 0, nullptr,
							OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

						if (lock == INVALID_HANDLE_VALUE)
						{
							const auto error = GetLastError();

							if (error != ERROR_SHARING_VIOLATION)
							{
								std::error_code journal_error;
								const auto interrupted = std::filesystem::exists(transaction / "installing", journal_error);
								recovery_required = interrupted || static_cast<bool>(journal_error);
							}

							throw std::runtime_error(localization::format(localization::entry::updater_err_lock_dir, error));
						}

						const auto close_lock = utils::finally([lock] { CloseHandle(lock); });
						load_revision(base);
						progress(localization::c_str(localization::entry::updater_status_checking_interrupted), -1.0f);
						if (!recover_install(base, transaction)) return;

						const auto has_client = bootstrapper::has_client(base);
						// The startup check can be stale when the player retries after reconnecting.
						const bool check_updates = launcher::get()->online_
							|| (!has_client && utils::http::has_internet_connection());
						if (check_updates)
						{
							try
							{
								const bool optional = deadline != std::chrono::steady_clock::time_point{}
									&& has_client && game && bootstrapper::has_game(base, *game);
								run_update(base, transaction, progress, optional ? deadline : std::chrono::steady_clock::time_point{});
							}
							catch (...)
							{
								utils::plutonium::require_install_path();
								recover_install(base, transaction);
								throw;
							}
							utils::plutonium::require_install_path();
							recover_install(base, transaction);
						}
						else if (!has_client)
						{
							throw std::runtime_error(localization::c_str(localization::entry::updater_err_needs_internet));
						}
					}
					catch (...)
					{
						if (!progress.cancelled())
						{
							update_failed = true;
							throw;
						}
					}
				};

				if (blocking)
				{
					work(overlay::progress{ overlay::task_slot::foreground });
				}
				else
				{
					overlay::run_task(localization::c_str(localization::entry::updater_task_preparing), work,
						{ .slot = overlay::task_slot::background });
				}
			}
			catch (const std::exception& e)
			{
				update_failed = true;
				printf("Could not start the Plutonium updater: %s\n", e.what());
			}
		}
	}

	namespace self
	{
		void update_self(const self_cdn_info* info, utils::nt::library& self, const progress_callback& progress)
		{
			const auto path = self.get_path();
			const auto old_path = with_suffix(path, ".old");
			const auto new_path = with_suffix(path, ".new");

			const auto discard_download = [&]
			{
				if (utils::io::file_exists(new_path))
				{
					utils::io::remove_file(new_path);
				}
			};

			try
			{
				const auto status = std::string(localization::get(localization::entry::updater_status_downloading_launcher));

#ifdef CPL_MANIFEST_TOOLS
				auto last_change = std::chrono::steady_clock::now();
				uint64_t received = 0;
#endif
				utils::http::download_file(info->url, new_path, [&](const uint64_t now, const uint64_t size)
				{
#ifdef CPL_MANIFEST_TOOLS
					if (received != now)
					{
						received = now;
						last_change = std::chrono::steady_clock::now();
					}
					if (std::chrono::steady_clock::now() - last_change >= 8s) return false;
#endif
					return report(progress, status, size ? static_cast<float>(now) / static_cast<float>(size) : -1.0f);
				});
			}
			catch (...)
			{
				discard_download();
				printf("Could not update the launcher...\n");
				return;
			}

			// safety checks
			if (!report(progress, std::string(localization::get(localization::entry::updater_status_verifying_launcher)), -1.0f)
				|| utils::io::file_size(new_path) != info->size
				|| !verify_file(new_path, info->sha1))
			{
				printf("erm...\n");
				discard_download();
				return;
			}

			report(progress, std::string(localization::get(localization::entry::updater_status_installing_launcher)), -1.0f);

#ifdef CPL_MANIFEST_TOOLS
			// Never terminate a patch worker between moving files and saving profile changes.
			overlay::cancel(overlay::task_slot::patches);
			tools::manifest_install::wait_for_commit();
#endif
			// a running exe can be renamed but not overwritten
			utils::io::move_file(path, old_path);
			utils::io::move_file(new_path, path);

			if (!utils::io::file_exists(path))
			{
				utils::io::move_file(old_path, path);
				printf("Could not install the launcher update...\n");
				return;
			}

			// the shortcut's batch file waits for a headless launcher, so that one waits for its replacement
			utils::nt::terminate(utils::nt::relaunch_self(launcher::get()->headless_));
		}

		self_cdn_info* parse_cdn_info(const std::string& data)
		{
			rapidjson::Document doc;
			doc.Parse(data.c_str());

			if (doc.HasParseError())
			{
				throw std::runtime_error(localization::c_str(localization::entry::updater_err_invalid_b2_json));
			}

			if (!doc.IsObject())
			{
				throw std::runtime_error(localization::c_str(localization::entry::updater_err_not_object));
			}

			auto obj = doc.GetObject();
			const auto valid = obj.HasMember("version")
				&& obj.HasMember("sha1")
				&& obj.HasMember("size")
				&& obj.HasMember("url")
				&& obj.HasMember("released_at");

			if (!valid || !obj["version"].IsString() || !obj["sha1"].IsString() || !obj["size"].IsUint()
				|| !obj["url"].IsString() || !obj["released_at"].IsString())
			{
				return nullptr;
			}

			const auto version = obj["version"].GetString();
			const auto hash = obj["sha1"].GetString();
			const auto size = obj["size"].GetUint();
			const auto url = obj["url"].GetString();
			const auto released_at = obj["released_at"].GetString();

			return new self_cdn_info{ version, hash, size, url, released_at };
		}

#ifdef CPL_MANIFEST_TOOLS
		static std::unique_ptr<const self_cdn_info> available;

		void start_check()
		{
			overlay::run_task(localization::c_str(localization::entry::updater_status_checking_launcher), [](const overlay::progress& progress)
			{
				run(progress);
			}, { .slot = overlay::task_slot::launcher_check });
		}

		void finish_check()
		{
			// A late metadata response must never interrupt Play or restart a running game.
			if (overlay::busy(overlay::task_slot::launcher_check))
			{
				overlay::cancel(overlay::task_slot::launcher_check);
				return;
			}
			if (!available) return;
			const auto install = [](const overlay::progress& progress)
			{
				utils::nt::library self{};
				update_self(available.get(), self, progress);
			};
			if (launcher::get()->headless_) install(overlay::progress{ overlay::task_slot::foreground });
			else overlay::run_task(localization::c_str(localization::entry::launcher_updating), install);
		}
#endif

		void run(const progress_callback& progress)
		{
			utils::nt::library self{};

			// remove leftovers from a previous update
			for (const auto* suffix : { ".old", ".new" })
			{
				const auto leftover = with_suffix(self.get_path(), suffix);
				if (utils::io::file_exists(leftover))
				{
					utils::io::remove_file(leftover);
				}
			}

#ifndef CPL_MANIFEST_TOOLS
			if (!utils::http::has_internet_connection())
			{
				printf("No internet connection, skipping the launcher update check...\n");
				return;
			}
#endif

			const auto checking = unknown_length(progress, std::string(localization::get(localization::entry::updater_status_checking_launcher)));
#ifdef CPL_MANIFEST_TOOLS
			const auto remote_json = utils::http::http_get(B2_UPDATER_URL, checking, std::chrono::seconds(8));
#else
			const auto remote_json = utils::http::http_get(B2_UPDATER_URL, checking);
#endif

			// no update found
			if (remote_json.empty())
			{
				return;
			}

			std::unique_ptr<const self_cdn_info> cdn_info(parse_cdn_info(remote_json));

			if (!cdn_info)
			{
				printf("Failed to check for self updates... didn't have all the info\n");
				return;
			}

			const auto hash_matches = verify_file(self.get_path(), cdn_info->sha1);
			if (!hash_matches)
			{
#ifdef CPL_MANIFEST_TOOLS
				available = std::move(cdn_info);
#else
				update_self(cdn_info.get(), self, progress);
#endif
			}
		}
	}
}
