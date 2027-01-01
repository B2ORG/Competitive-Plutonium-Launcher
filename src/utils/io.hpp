#pragma once

namespace utils::io
{
	// Exclusive lock on a lock file, shared with other launcher processes. Blocks until it's free.
	class file_lock
	{
	public:
		// thrown when `waiting` gives up
		struct cancelled : std::runtime_error
		{
			cancelled() : std::runtime_error("Cancelled while waiting for another launcher.") {}
		};

		// `what` names the locked data in error messages, e.g. "the profile store".
		// While another process holds the lock, `waiting` is called every 250 ms by default; returning false gives up.
		file_lock(const std::filesystem::path& path, std::string_view what,
			const std::function<bool()>& waiting = {}, unsigned poll_ms = 250);
		~file_lock();

		file_lock(const file_lock&) = delete;
		file_lock& operator=(const file_lock&) = delete;

	private:
		HANDLE handle_;
	};

	bool remove_file(const std::filesystem::path& file);
	bool move_file(const std::filesystem::path& src, const std::filesystem::path& target);
	bool write_stream_atomically(const std::filesystem::path& path, const std::function<void(std::ostream&)>& write);
	bool write_file_atomically(const std::filesystem::path& path, const std::string& data);
	bool file_exists(const std::string& file);
	bool write_file(const std::string& file, const std::string& data, bool append = false);
	bool read_file(const std::string& file, std::string* data);
	std::string read_file(const std::string& file);
	size_t file_size(const std::string& file);

	bool create_directory(const std::filesystem::path& directory);
	bool directory_exists(const std::filesystem::path& directory);
	bool directory_is_empty(const std::filesystem::path& directory);
	void copy_folder(const std::filesystem::path& src, const std::filesystem::path& target);

	bool file_exists(const std::wstring& file);
	bool write_file(const std::wstring& file, const std::string& data, bool append = false);
	bool read_file(const std::wstring& file, std::string* data);
	std::string read_file(const std::wstring& file);
	std::size_t file_size(const std::wstring& file);

	// Paths in settings are UTF-8, see string::from_utf8.
	std::filesystem::path path_from_utf8(const std::string& path);
	std::string path_to_utf8(const std::filesystem::path& path, bool generic = false);

	std::vector<std::filesystem::path> list_files(const std::filesystem::path& directory, bool recursive = false);
}
