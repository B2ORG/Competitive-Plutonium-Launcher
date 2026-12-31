#include <std_include.hpp>

#ifdef CPL_MANIFEST_TOOLS
#include "manifest_archive.hpp"
#include "tool_manifest.hpp"
#include "finally.hpp"
#include <archive.h>
#include <archive_entry.h>

namespace utils::manifest_archive
{
	namespace
	{
		namespace fs = std::filesystem;
		using namespace tool_manifest;

		// Read regular entries as data only. No archive path is passed to a disk extractor.
		template <typename Visitor>
		void visit(const fs::path& source, const std::string& label, Visitor visitor, const std::function<bool(float)>& progress = {})
		{
			auto* reader = archive_read_new();
			if (!reader) throw std::bad_alloc();
			const auto cleanup = finally([&] { archive_read_free(reader); });
			const auto invalid = [&]
			{
				const auto* reason = archive_error_string(reader);
				printf("Archive %s: %s\n", label.c_str(), reason ? reason : "invalid or oversized entry");
				return validation_error(localization::format(localization::entry::patches_err_archive_extract, label));
			};
			// Only built-in codecs. Do not let libarchive run external filter programs.
			if (archive_read_support_filter_gzip(reader) != ARCHIVE_OK
				|| archive_read_support_format_zip(reader) != ARCHIVE_OK
				|| archive_read_support_format_7zip(reader) != ARCHIVE_OK
				|| archive_read_support_format_rar(reader) != ARCHIVE_OK
				|| archive_read_support_format_rar5(reader) != ARCHIVE_OK
				|| archive_read_support_format_tar(reader) != ARCHIVE_OK) throw invalid();
			if (archive_read_open_filename_w(reader, source.c_str(), 65536) != ARCHIVE_OK)
				throw validation_error(localization::c_str(localization::entry::patches_err_archive_format));

			const auto compressed = fs::file_size(source);
			std::vector<char> buffer(128 * 1024);
			uint64_t total = 0;
			size_t count = 0;
			archive_entry* entry = nullptr;
			for (;;)
			{
				const auto status = archive_read_next_header(reader, &entry);
				if (status == ARCHIVE_EOF) break;
				if (status != ARCHIVE_OK || ++count > 65536 || archive_entry_is_encrypted(entry)
					|| archive_entry_hardlink(entry) || archive_entry_symlink(entry)) throw invalid();
				if (archive_entry_filetype(entry) == AE_IFDIR) continue;
				if (archive_entry_filetype(entry) != AE_IFREG || !archive_entry_size_is_set(entry)) throw invalid();
				const auto size = archive_entry_size(entry);
				if (size < 0 || size > (1ll << 30) || (total += size) > (4ull << 30)) throw invalid();
				const auto* wide = archive_entry_pathname_w(entry);
				if (!wide) throw invalid();
				auto name = string::to_utf8(wide);
				std::ranges::replace(name, '\\', '/');
				size_t start = 0;
				while (name.compare(start, 2, "./") == 0) start += 2;
				name.erase(0, start);
				bool cancelled = false;
				visitor(name, [&](member& item)
				{
					std::ofstream out;
					if (!item.staged.empty()) out.open(item.staged, std::ios::binary);
					file_hasher hash;
					std::uint32_t crc = 0;
					for (auto remaining = size; remaining > 0;)
					{
						if (progress && !progress(compressed ? static_cast<float>(archive_filter_bytes(reader, -1)) / compressed : -1.0f))
						{
							cancelled = true;
							return false;
						}
						const auto got = archive_read_data(reader, buffer.data(), buffer.size());
						if (got <= 0 || got > remaining) throw invalid();
						if (!hash.append({ reinterpret_cast<const uint8_t*>(buffer.data()), static_cast<size_t>(got) }, &crc))
							throw invalid();
						if (!item.staged.empty() && !out.write(buffer.data(), got))
							throw std::runtime_error(localization::c_str(localization::entry::patches_err_archive_stage));
						remaining -= got;
					}
					uint8_t extra;
					if (archive_read_data(reader, &extra, 1) != 0) throw invalid();
					if (!item.staged.empty())
					{
						out.close();
						if (!out) throw std::runtime_error(localization::c_str(localization::entry::patches_err_archive_stage));
					}
					item.sha256 = hash.finish();
					if (item.sha256.empty()) throw invalid();
					item.crc32 = crc32::to_readable_string(crc);
					return true;
				});
				if (cancelled) return;
			}
			if (archive_read_close(reader) != ARCHIVE_OK) throw invalid();
		}

		bool verified(const file& expected, const member& data)
		{
			return !expected.digest().empty()
				&& (expected.crc32.empty() || data.crc32 == expected.crc32)
				&& (expected.sha256.empty() || data.sha256 == expected.sha256);
		}

		// Match a complete folder component, ignoring any enclosing language or distribution folder.
		std::string package_folder(const std::string& name, const fs::path& package)
		{
			for (size_t pos = 0, end; (end = name.find('/', pos)) != name.npos; pos = end + 1)
			{
				if (same_path(io::path_from_utf8(name.substr(pos, end - pos)), package.filename()))
					return name.substr(0, end + 1);
			}
			return {};
		}

		fs::path asset_path(const std::string& tail)
		{
			const auto relative = io::path_from_utf8(tail);
			if (tail.size() > 200 || tail.contains("//") || !safe_package_path(relative))
				throw validation_error(localization::c_str(localization::entry::patches_err_unsafe_path));
			return relative;
		}
	}

	std::vector<member> stage_packages(const fs::path& source, const fs::path& directory,
		const std::string& label, const std::function<bool(float)>& progress, const bool verify_only)
	{
		std::vector<member> entries;
		if (!verify_only) fs::create_directory(directory);
		visit(source, label, [&](const std::string& name, auto write)
		{
			// Only numeric temporary names reach the filesystem.
			auto& item = entries.emplace_back(member{ name });
			if (!verify_only) item.staged = directory / std::to_string(entries.size());
			write(item);
		}, progress);
		return entries;
	}

	void select_package(const std::vector<member>& entries, const std::vector<file>& expected,
		const std::function<void(const file&, const fs::path&)>& stage)
	{
		const auto& first = expected.at(0);
		const auto label = io::path_to_utf8(first.package.filename());
		const auto ambiguous = [&]
		{
			return validation_error(localization::format(localization::entry::patches_err_archive_member, label));
		};
		// Listed files in one package can share a filename in different folders.
		// Match them by filename and checksum, preserving multiplicity for identical copies.
		struct requirement
		{
			fs::path leaf;
			const file* sample = nullptr;
			size_t count = 0;
		};
		std::vector<requirement> reqs;
		for (const auto& f : expected)
		{
			const auto leaf = f.path.filename();
			const auto it = std::ranges::find_if(reqs, [&](const requirement& r)
			{
				return same_path(r.leaf, leaf) && r.sample->sha256 == f.sha256 && r.sample->crc32 == f.crc32;
			});
			if (it != reqs.end()) ++it->count;
			else reqs.push_back({ leaf, &f, 1 });
		}
		const auto find_requirement = [&](const fs::path& leaf, const member& data) -> size_t
		{
			size_t found = reqs.size();
			if (data.sha256.empty()) return found;
			for (size_t r = 0; r < reqs.size(); ++r)
			{
				if (!same_path(reqs[r].leaf, leaf) || !verified(*reqs[r].sample, data)) continue;
				if (found != reqs.size()) throw ambiguous();
				found = r;
			}
			return found;
		};

		// Prefer a complete named package, even when other languages share an asset.
		// Keep the full matching paths for distributions with no named package.
		std::map<std::string, std::vector<size_t>> folders;
		std::vector<std::vector<std::string>> matches(reqs.size());
		for (const auto& data : entries)
		{
			const auto& name = data.name;
			const auto leaf = io::path_from_utf8(name.substr(name.rfind('/') + 1));
			const auto req = find_requirement(leaf, data);
			if (req == reqs.size()) continue;
			matches[req].push_back(name);
			const auto folder = package_folder(name, first.package);
			if (!folder.empty()) ++folders.try_emplace(folder, reqs.size()).first->second[req];
		}
		std::string selected;
		for (const auto& [folder, counts] : folders)
		{
			bool complete_folder = true;
			for (size_t r = 0; r < reqs.size(); ++r)
			{
				if (counts[r] != reqs[r].count)
				{
					complete_folder = false;
					break;
				}
			}
			if (!complete_folder) continue;
			if (!selected.empty()) throw ambiguous();
			selected = folder;
		}
		if (selected.empty())
		{
			// A root anchor prevents combining, for example, English/mod.ff and
			// French/mod.iwd. An empty prefix deliberately selects the archive root.
			std::vector<std::string> parents;
			for (size_t r = 0; r < reqs.size(); ++r)
			{
				if (matches[r].size() != reqs[r].count) throw ambiguous();
				for (const auto& name : matches[r])
				{
					asset_path(name);
					parents.push_back(name.substr(0, name.rfind('/') + 1));
				}
			}
			selected = *std::ranges::min_element(parents, {}, &std::string::size);
			if (!std::ranges::all_of(parents, [&](const auto& dir) { return dir.starts_with(selected); }))
				throw ambiguous();
		}

		// Stage every member of the selected subtree; unmatched copies with other
		// contents are supplemental, while extra identical copies remain ambiguous.
		std::vector<size_t> staged(reqs.size(), 0);
		for (const auto& data : entries)
		{
			const auto& name = data.name;
			if (!name.starts_with(selected)) continue;
			const auto relative = asset_path(name.substr(selected.size()));
			const auto leaf = relative.filename();
			const auto req = find_requirement(leaf, data);
			const bool supplemental = req == reqs.size();
			if (data.sha256.empty()) throw ambiguous();
			auto asset = first;
			asset.path = first.package / relative;
			asset.supplemental = supplemental;
			asset.crc32 = data.crc32;
			asset.sha256 = data.sha256;
			if (!supplemental)
			{
				if (staged[req] >= reqs[req].count) throw ambiguous();
				++staged[req];
			}
			stage(asset, data.staged);
		}
		for (size_t r = 0; r < reqs.size(); ++r)
		{
			if (staged[r] != reqs[r].count) throw ambiguous();
		}
	}

	const member& select_loose(const std::vector<member>& entries, const file& expected)
	{
		const member* found = nullptr;
		for (const auto& data : entries)
		{
			if (!verified(expected, data)) continue;
			if (found && found->sha256 != data.sha256)
				throw validation_error(localization::format(localization::entry::patches_err_archive_member,
					io::path_to_utf8(expected.path.filename())));
			found = &data;
		}
		if (!found) throw validation_error(localization::format(localization::entry::patches_err_archive_member,
			io::path_to_utf8(expected.path.filename())));
		return *found;
	}
}
#endif
