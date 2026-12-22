#pragma once

#include <span>

namespace utils::zip
{
	std::vector<std::filesystem::path> extract(const std::filesystem::path& archive,
		const std::filesystem::path& destination,
		const std::function<bool(size_t, size_t)>& progress = {});

	// the archive could not be written, e.g. a read-only folder or a full disk
	struct write_error : std::runtime_error
	{
		write_error() : std::runtime_error("Could not write the zip archive") {}
	};

	// Creates an archive on disk without loading whole files into memory. Throws write_error when it
	// can't be written. Entry names are UTF-8 with forward slashes.
	class writer
	{
	public:
		// called with the number of bytes just read from a file
		using read_callback = std::function<void(size_t)>;

		explicit writer(const std::filesystem::path& archive);

		void add_directory(const std::string& name);
		void add_data(const std::string& name, std::string_view data);
		// Returns false when the file can't be read. If that happens halfway, the part read so far is kept.
		bool add_file(const std::string& name, const std::filesystem::path& file, const read_callback& on_read = {});
		void finish();

	private:
		struct written_entry
		{
			std::string name;
			uint32_t time;
			uint32_t crc;
			uint32_t compressed_size;
			uint32_t size;
			uint32_t offset;
			uint32_t attributes;
		};

		// `read` fills the buffer and returns the number of bytes, 0 at the end
		void add(const std::string& name, uint32_t time, const std::function<size_t(std::span<uint8_t>)>& read);
		void write(const void* data, size_t size);
		void write_local_header(const written_entry& item);
		uint32_t offset();

		std::ofstream stream_;
		std::vector<written_entry> entries_;
	};
}
