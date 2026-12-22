#include <std_include.hpp>

#include "localization.hpp"
#include "reporter.hpp"

#include <utils/finally.hpp>
#include <utils/plutonium.hpp>
#include <utils/system_report.hpp>
#include <utils/zip.hpp>
#include <version.hpp>

#include <bcrypt.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <ranges>
#include <regex>
#include <span>

#pragma comment(lib, "bcrypt.lib")

namespace reporter
{
	namespace
	{
		using localization::entry;
		using utils::io::path_to_utf8;
		using allocator = rapidjson::Document::AllocatorType;

		// The standalone reporter release whose output this matches. Readers see these differences:
		// launcher_revision and unreadable_files in general.json, numbered event files and compressed entries.
		constexpr auto format_version = "1.4";
		constexpr std::array<std::string_view, 3> game_ids{ "t4", "t5", "t6" };

		// where each step ends on the progress bar
		constexpr auto hashing_end = 0.55f;
		constexpr auto system_end = 0.6f;

		std::string file_name(const std::filesystem::path& path)
		{
			return utils::string::to_lower(path_to_utf8(path.filename()));
		}

		bool is_log(const std::filesystem::path& path)
		{
			return file_name(path).find(".log") != std::string::npos;
		}

		bool is_config(const std::filesystem::path& path)
		{
			return file_name(path).ends_with(".cfg");
		}

		std::vector<std::filesystem::directory_entry> list_directory(const std::filesystem::path& directory)
		{
			std::vector<std::filesystem::directory_entry> entries;
			std::error_code error;
			for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error))
			{
				entries.push_back(*it);
			}
			return entries;
		}

		bool contains(const std::filesystem::path& directory, const std::filesystem::path& path)
		{
			return std::ranges::mismatch(directory, path).in1 == directory.end();
		}

		// Unlike recursive_directory_iterator, an unreadable folder only skips that folder.
		// Links to folders outside the install are followed, each target once so links can't loop.
		template <typename Func>
		void walk_files(const std::filesystem::path& directory, const std::filesystem::path& root,
			std::set<std::filesystem::path>& followed, Func&& visit)
		{
			for (const auto& item : list_directory(directory))
			{
				std::error_code error;
				if (item.is_directory(error))
				{
					// not every reparse point is a link, OneDrive marks all of its folders as one
					const auto type = item.symlink_status(error).type();
					if (type == std::filesystem::file_type::symlink || type == std::filesystem::file_type::junction)
					{
						const auto target = std::filesystem::canonical(item.path(), error);
						if (error || contains(root, target) || contains(target, root) || !followed.insert(target).second)
						{
							continue;
						}
					}
					walk_files(item.path(), root, followed, visit);
				}
				else if (item.is_regular_file(error))
				{
					visit(item);
				}
			}
		}

		template <typename Func>
		void walk_files(const std::filesystem::path& directory, const std::filesystem::path& root, Func&& visit)
		{
			std::error_code error;
			const auto base = std::filesystem::canonical(root, error);
			const auto start = std::filesystem::canonical(directory, error);
			if (!error && contains(start, base))
			{
				return;
			}

			std::set<std::filesystem::path> followed;
			walk_files(directory, base, followed, visit);
		}

		std::vector<std::filesystem::path> find_logs(const std::filesystem::path& root, const std::string_view game_id)
		{
			std::vector<std::filesystem::path> files;
			const auto add_logs = [&](const std::filesystem::path& folder, const bool rotated)
			{
				for (const auto& item : list_directory(folder))
				{
					std::error_code error;
					if (item.is_regular_file(error)
						&& (rotated ? is_log(item.path()) : file_name(item.path()).ends_with(".log")))
					{
						files.push_back(item.path());
					}
				}
			};

			const auto storage = root / "storage" / game_id;
			add_logs(storage / "main", true);
			for (const auto& mod : list_directory(storage / "mods"))
			{
				std::error_code error;
				if (mod.is_directory(error))
				{
					add_logs(mod.path(), false);
				}
			}
			return files;
		}

		bool is_plutonium_directory(const std::filesystem::path& root)
		{
			std::error_code error;
			return std::filesystem::is_directory(root / "bin", error)
				&& std::filesystem::is_directory(root / "storage", error);
		}

		// plutonium-r5369-t5sp-2026-12-06_02-59-17[-minimal].dmp
		std::vector<crash> find_crashes(const std::filesystem::path& directory)
		{
			static const std::regex pattern(
				R"((plutonium-(r\d{4,5})-(t[456])(\w\w)-(\d{4})-(\d\d)-(\d\d)_(\d\d)-(\d\d)-(\d\d)).*)");

			std::map<std::string, crash> crashes;
			for (const auto& item : list_directory(directory))
			{
				const auto name = path_to_utf8(item.path().filename());
				std::smatch match;
				std::error_code error;
				if (!item.is_regular_file(error) || !std::regex_match(name, match, pattern))
				{
					continue;
				}

				auto& found = crashes[match[1]];
				if (found.files.empty())
				{
					const auto number = [&](const size_t group)
					{
						return static_cast<WORD>(std::stoi(match[group]));
					};
					found.revision = match[2];
					found.game_id = match[3];
					found.mode = match[4];
					found.time = { number(5), number(6), 0, number(7), number(8), number(9), number(10), 0 };
				}

				const auto size = item.file_size(error);
				found.size += error ? 0 : size;
				found.files.push_back(item.path());
			}

			std::vector<crash> sorted;
			for (auto& found : crashes | std::views::values)
			{
				sorted.push_back(std::move(found));
			}
			std::ranges::sort(sorted, std::greater{}, [](const crash& c)
			{
				return std::tuple{ c.time.wYear, c.time.wMonth, c.time.wDay, c.time.wHour, c.time.wMinute, c.time.wSecond };
			});
			return sorted;
		}

		class hasher
		{
		public:
			explicit hasher(const wchar_t* algorithm)
			{
				if (BCryptOpenAlgorithmProvider(&algorithm_, algorithm, nullptr, 0) < 0)
				{
					throw std::runtime_error("Could not open a hash provider");
				}
			}

			~hasher()
			{
				reset();
				BCryptCloseAlgorithmProvider(algorithm_, 0);
			}

			hasher(const hasher&) = delete;
			hasher& operator=(const hasher&) = delete;

			void begin()
			{
				reset();
				check(BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0));
			}

			void update(const std::span<uint8_t> data)
			{
				check(BCryptHashData(hash_, data.data(), static_cast<ULONG>(data.size()), 0));
			}

			std::string finish()
			{
				DWORD size = 0;
				ULONG written = 0;
				check(BCryptGetProperty(algorithm_, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&size),
					sizeof(size), &written, 0));
				std::vector<uint8_t> digest(size);
				check(BCryptFinishHash(hash_, digest.data(), size, 0));

				std::string text;
				for (const auto byte : digest)
				{
					text += std::format("{:02x}", byte);
				}
				return text;
			}

		private:
			void reset()
			{
				if (hash_)
				{
					BCryptDestroyHash(std::exchange(hash_, nullptr));
				}
			}

			static void check(const NTSTATUS status)
			{
				if (status < 0)
				{
					throw std::runtime_error("Could not hash a file");
				}
			}

			BCRYPT_ALG_HANDLE algorithm_{};
			BCRYPT_HASH_HANDLE hash_{};
		};

		class builder
		{
		public:
			builder(const install& source, const progress_callback& progress)
				: source_(source), progress_(progress)
			{
				json_.SetObject();
			}

			result build(const std::string& game_id, const crash* problem, const std::filesystem::path& directory)
			{
				try
				{
					return write(game_id, problem, directory);
				}
				catch (const utils::zip::write_error&)
				{
					throw std::runtime_error(localization::format(entry::reporter_err_folder, path_to_utf8(directory)));
				}
			}

		private:
			result write(const std::string& game_id, const crash* problem, const std::filesystem::path& directory)
			{
				const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
				const auto file = directory / std::format("b2-report-{}.zip", now);
				auto temp = file;
				temp += L".tmp";

				// first, so a folder that can't be written to fails right away
				auto cleanup = utils::finally([&] { DeleteFileW(temp.c_str()); });
				utils::zip::writer zip(temp);

				auto hashes = hash_files(temp.filename());

				report(entry::reporter_status_system, hashing_end);
				auto hardware = utils::system_report::hardware(alloc());
				report(entry::reporter_status_system, hashing_end);
				const auto events = utils::system_report::crash_events(source_.root,
					problem ? std::optional{ problem->time } : std::nullopt);
				report(entry::reporter_status_system, hashing_end);
				auto power = utils::system_report::power_settings(alloc());

				zip.add_directory("configs");
				add_files(zip, "configs", find_configs(), system_end, system_end);
				zip.add_directory("logs");
				auto logs = find_logs(source_.root, game_id);
				if (problem)
				{
					logs.insert(logs.begin(), problem->files.begin(), problem->files.end());
				}
				add_files(zip, "logs", logs, system_end, 1.0f);
				zip.add_directory("events");
				for (size_t i = 0; i < events.size(); ++i)
				{
					zip.add_data(std::format("events/{:03}.xml", i + 1), events[i]);
				}

				// last, so it can name the files that could not be read
				zip.add_data("general.json", describe(game_id, hashes, hardware, power));
				zip.finish();

				if (!MoveFileW(temp.c_str(), file.c_str()))
				{
					throw utils::zip::write_error();
				}
				std::error_code error;
				const auto size = std::filesystem::file_size(file, error);
				return { file, error ? 0 : size, unreadable_.size() };
			}

			allocator& alloc()
			{
				return json_.GetAllocator();
			}

			rapidjson::Value text(const std::string_view value)
			{
				return { value.data(), static_cast<rapidjson::SizeType>(value.size()), alloc() };
			}

			std::string relative_path(const std::filesystem::path& path, const bool generic) const
			{
				return path_to_utf8(path.lexically_relative(source_.root), generic);
			}

			void report(const entry status, const float fraction) const
			{
				if (!progress_(std::string{ localization::get(status) }, fraction))
				{
					throw std::runtime_error("Cancelled");
				}
			}

			// checksums of the installed files, without logs, configs and demos that differ on every PC
			rapidjson::Value hash_files(const std::filesystem::path& own_archive)
			{
				report(entry::reporter_status_hashing, 0.0f);

				std::vector<std::filesystem::directory_entry> files;
				uint64_t total = 0;
				for (const auto* folder : { "bin", "games", "launcher", "plugins", "storage" })
				{
					walk_files(source_.root / folder, source_.root, [&](const std::filesystem::directory_entry& item)
					{
						const auto& path = item.path();
						if (is_log(path) || is_config(path) || file_name(path.parent_path()) == "demos"
							|| path.filename() == own_archive)
						{
							return;
						}
						std::error_code error;
						const auto size = item.file_size(error);
						total += error ? 0 : size;
						files.push_back(item);
					});
				}

				hasher sha1(BCRYPT_SHA1_ALGORITHM), sha256(BCRYPT_SHA256_ALGORITHM);
				std::vector<uint8_t> buffer(1024 * 1024);
				uint64_t done = 0;

				rapidjson::Value rows(rapidjson::kArrayType);
				for (const auto& item : files)
				{
					const auto& path = item.path();
					const auto handle = CreateFileW(path.c_str(), GENERIC_READ,
						FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
						FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
					if (handle == INVALID_HANDLE_VALUE)
					{
						unreadable_.insert(relative_path(path, false));
						continue;
					}
					const auto _ = utils::finally([&] { CloseHandle(handle); });

					sha1.begin();
					sha256.begin();
					uint32_t crc = 0;
					uint64_t size = 0;
					DWORD count = 0;
					auto readable = false;
					while ((readable = ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
						&& count)
					{
						const std::span data(buffer.data(), count);
						sha1.update(data);
						sha256.update(data);
						crc = ::crc32(crc, data.data(), count);
						size += count;
						done += count;
						report(entry::reporter_status_hashing, total
							? hashing_end * static_cast<float>(std::min(1.0, static_cast<double>(done) / static_cast<double>(total)))
							: hashing_end);
					}
					if (!readable)
					{
						unreadable_.insert(relative_path(path, false));
						continue;
					}

					rapidjson::Value hashes(rapidjson::kObjectType);
					hashes.AddMember("crc32", text(std::format("0x{:08X}", crc)), alloc());
					hashes.AddMember("sha1", text(sha1.finish()), alloc());
					hashes.AddMember("sha256", text(sha256.finish()), alloc());

					rapidjson::Value row(rapidjson::kObjectType);
					row.AddMember("path", text(relative_path(path, false)), alloc());
					row.AddMember("hashes", hashes, alloc());
					row.AddMember("size", size, alloc());
					rows.PushBack(row, alloc());
				}
				return rows;
			}

			std::vector<std::filesystem::path> find_configs() const
			{
				std::vector<std::filesystem::path> files;
				std::error_code error;
				for (const auto* name : { "info.json", "storage/t5/players/competitive-t5.json" })
				{
					auto path = source_.root / name;
					if (std::filesystem::is_regular_file(path, error))
					{
						files.push_back(path.make_preferred());
					}
				}
				for (const auto game : game_ids)
				{
					walk_files(source_.root / "storage" / game, source_.root, [&](const std::filesystem::directory_entry& item)
					{
						if (is_config(item.path()))
						{
							files.push_back(item.path());
						}
					});
				}
				return files;
			}

			void add_files(utils::zip::writer& zip, const std::string& folder,
				const std::vector<std::filesystem::path>& files, const float from, const float to)
			{
				uint64_t total = 0, done = 0;
				for (const auto& file : files)
				{
					std::error_code error;
					const auto size = std::filesystem::file_size(file, error);
					total += error ? 0 : size;
				}

				report(entry::reporter_status_writing, from);
				for (const auto& file : files)
				{
					const auto complete = zip.add_file(std::format("{}/{}", folder, relative_path(file, true)), file,
						[&](const size_t count)
					{
						done += count;
						const auto part = total ? std::min(1.0, static_cast<double>(done) / static_cast<double>(total)) : 1.0;
						report(entry::reporter_status_writing, std::lerp(from, to, static_cast<float>(part)));
					});
					if (!complete)
					{
						unreadable_.insert(relative_path(file, false));
					}
				}
			}

			std::string describe(const std::string& game_id, rapidjson::Value& hashes,
				rapidjson::Value& hardware, rapidjson::Value& power)
			{
				SYSTEMTIME now{};
				GetLocalTime(&now);

				json_.AddMember("reporter_version", rapidjson::StringRef(format_version), alloc());
				json_.AddMember("launcher_revision", GIT_REVISION_STR, alloc());
				json_.AddMember("root_path", text(path_to_utf8(source_.root)), alloc());
				json_.AddMember("game", text(game_id), alloc());
				json_.AddMember("created_at", text(std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}",
					now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond)), alloc());
				json_.AddMember("crashdumps_detected", source_.has_crashdumps, alloc());
				json_.AddMember("file_hashes", hashes, alloc());
				json_.AddMember("hardware_info", hardware, alloc());
				json_.AddMember("power_settings", power, alloc());

				rapidjson::Value unreadable(rapidjson::kArrayType);
				for (const auto& path : unreadable_)
				{
					unreadable.PushBack(text(path), alloc());
				}
				json_.AddMember("unreadable_files", unreadable, alloc());

				rapidjson::StringBuffer buffer;
				rapidjson::PrettyWriter writer(buffer);
				json_.Accept(writer);
				return { buffer.GetString(), buffer.GetSize() };
			}

			const install& source_;
			const progress_callback& progress_;
			rapidjson::Document json_;
			std::set<std::string> unreadable_;
		};
	}

	install inspect(const config::user_config& settings)
	{
		install found;
		// Windows event log entries spell paths this way
		auto root = utils::plutonium::get_install_path(settings).lexically_normal().make_preferred();
		if (!root.has_filename())
		{
			root = root.parent_path();
		}
		if (!is_plutonium_directory(root))
		{
			return found;
		}

		found.root = root;
		found.has_crashdumps = !list_directory(root / "crashdumps").empty();
		found.crashes = find_crashes(root / "crashdumps");
		for (const auto game : game_ids)
		{
			if (!find_logs(root, game).empty())
			{
				found.games_with_logs.emplace(game);
			}
		}
		return found;
	}

	std::filesystem::path downloads_directory()
	{
		PWSTR path = nullptr;
		const auto found = SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &path));
		const auto _ = utils::finally([&] { CoTaskMemFree(path); });

		return found ? std::filesystem::path(path) : std::filesystem::path{};
	}

	result create(const install& source, const std::string& game_id, const crash* problem,
		const std::filesystem::path& directory, const progress_callback& progress)
	{
		const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		const auto _ = utils::finally([&]
		{
			if (SUCCEEDED(com))
			{
				CoUninitialize();
			}
		});
		return builder(source, progress).build(game_id, problem, directory);
	}
}
