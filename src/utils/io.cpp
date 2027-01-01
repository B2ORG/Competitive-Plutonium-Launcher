#include <std_include.hpp>

#include "io.hpp"
#include "finally.hpp"
#include "string.hpp"

#include <components/localization.hpp>

namespace utils::io
{
	bool remove_file(const std::filesystem::path& file)
	{
		if (DeleteFileW(file.wstring().data()) != FALSE)
		{
			return true;
		}

		return GetLastError() == ERROR_FILE_NOT_FOUND;
	}

	bool move_file(const std::filesystem::path& src, const std::filesystem::path& target)
	{
		return MoveFileW(src.wstring().data(), target.wstring().data()) == TRUE;
	}

	bool write_file_atomically(const std::filesystem::path& path, const std::string& data)
	{
		return write_stream_atomically(path, [&](std::ostream& out)
		{
			out.write(data.data(), static_cast<std::streamsize>(data.size()));
		});
	}

	bool write_stream_atomically(const std::filesystem::path& path, const std::function<void(std::ostream&)>& write)
	{
		std::error_code error;
		std::filesystem::create_directories(path.parent_path(), error);
		if (error)
		{
			return false;
		}

		GUID id;
		wchar_t suffix[39];
		if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, ARRAYSIZE(suffix)))
		{
			return false;
		}

		auto temp = path;
		temp += suffix;
		temp += L".tmp";
		const auto cleanup = finally([&] { DeleteFileW(temp.c_str()); });
		std::ofstream file(temp, std::ios::binary);
		if (!file) return false;
		write(file);
		file.close();

		return file.good() && MoveFileExW(temp.c_str(), path.c_str(),
			MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
	}

	bool file_exists(const std::string& file)
	{
		return std::ifstream(file).good();
	}

	bool write_file(const std::string& file, const std::string& data, const bool append)
	{
		const auto pos = file.find_last_of("/\\");
		if (pos != std::string::npos)
		{
			create_directory(file.substr(0, pos));
		}

		std::ofstream stream(
			file, std::ios::binary | std::ofstream::out | (append ? std::ofstream::app : 0));

		if (stream.is_open())
		{
			stream.write(data.data(), static_cast<std::streamsize>(data.size()));
			stream.close();
			return true;
		}

		return false;
	}

	std::string read_file(const std::string& file)
	{
		std::string data;
		read_file(file, &data);
		return data;
	}

	bool read_file(const std::string& file, std::string* data)
	{
		if (!data) return false;
		data->clear();

		if (file_exists(file))
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream.is_open()) return false;

			stream.seekg(0, std::ios::end);
			const std::streamsize size = stream.tellg();
			stream.seekg(0, std::ios::beg);

			if (size > -1)
			{
				data->resize(static_cast<std::uint32_t>(size));
				stream.read(data->data(), size);
				stream.close();
				return true;
			}
		}

		return false;
	}

	std::size_t file_size(const std::string& file)
	{
		if (file_exists(file))
		{
			std::ifstream stream(file, std::ios::binary);

			if (stream.good())
			{
				stream.seekg(0, std::ios::end);
				return static_cast<std::size_t>(stream.tellg());
			}
		}

		return 0;
	}

	bool create_directory(const std::filesystem::path& directory)
	{
		return std::filesystem::create_directories(directory);
	}

	bool directory_exists(const std::filesystem::path& directory)
	{
		return std::filesystem::is_directory(directory);
	}

	bool directory_is_empty(const std::filesystem::path& directory)
	{
		return std::filesystem::is_empty(directory);
	}

	void copy_folder(const std::filesystem::path& src, const std::filesystem::path& target)
	{
		std::filesystem::copy(src, target,
		                      std::filesystem::copy_options::overwrite_existing |
		                      std::filesystem::copy_options::recursive);
	}


	bool file_exists(const std::wstring& file)
	{
		return std::ifstream(file).good();
	}

	bool write_file(const std::wstring& file, const std::string& data, const bool append)
	{
		const auto pos = file.find_last_of(L"/\\");
		if (pos != std::string::npos)
		{
			create_directory(file.substr(0, pos));
		}

		std::ofstream stream(
			file, std::ios::binary | std::ofstream::out | (append ? std::ofstream::app : 0));

		if (stream.is_open())
		{
			stream.write(data.data(), static_cast<std::streamsize>(data.size()));
			stream.close();
			return stream.good();
		}

		return false;
	}

	std::string read_file(const std::wstring& file)
	{
		std::string data;
		read_file(file, &data);
		return data;
	}

	bool read_file(const std::wstring& file, std::string* data)
	{
		if (!data) return false;
		data->clear();

		if (file_exists(file))
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream.is_open()) return false;

			stream.seekg(0, std::ios::end);
			const std::streamsize size = stream.tellg();
			stream.seekg(0, std::ios::beg);

			if (size > -1)
			{
				data->resize(static_cast<uint32_t>(size));
				stream.read(data->data(), size);
				stream.close();
				return true;
			}
		}

		return false;
	}

	std::size_t file_size(const std::wstring& file)
	{
		if (file_exists(file))
		{
			std::ifstream stream(file, std::ios::binary);

			if (stream.good())
			{
				stream.seekg(0, std::ios::end);
				return static_cast<std::size_t>(stream.tellg());
			}
		}

		return 0;
	}

	file_lock::file_lock(const std::filesystem::path& path, const std::string_view what,
		const std::function<bool()>& waiting, const unsigned poll_ms)
	{
		std::filesystem::create_directories(path.parent_path());
		handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
			FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (handle_ == INVALID_HANDLE_VALUE)
		{
			throw std::runtime_error(localization::format(localization::entry::io_err_open_lock, what));
		}

		// without a callback, LockFileEx itself waits
		const DWORD flags = LOCKFILE_EXCLUSIVE_LOCK | (waiting ? LOCKFILE_FAIL_IMMEDIATELY : 0);
		OVERLAPPED range{};
		while (!LockFileEx(handle_, flags, 0, 1, 0, &range))
		{
			const auto busy = waiting && GetLastError() == ERROR_LOCK_VIOLATION;
			if (!busy || !waiting())
			{
				CloseHandle(handle_);
				if (busy)
				{
					throw cancelled();
				}
				throw std::runtime_error(localization::format(localization::entry::io_err_lock, what));
			}
			Sleep(poll_ms);
		}
	}

	file_lock::~file_lock()
	{
		OVERLAPPED range{};
		UnlockFileEx(handle_, 0, 1, 0, &range);
		CloseHandle(handle_);
	}

	std::filesystem::path path_from_utf8(const std::string& path)
	{
		return string::from_utf8(path);
	}

	std::string path_to_utf8(const std::filesystem::path& path, const bool generic)
	{
		return string::to_utf8(generic ? path.generic_wstring() : path.native());
	}

	std::vector<std::filesystem::path> list_files(const std::filesystem::path& directory, const bool recursive)
	{
		std::error_code code{};
		std::vector<std::filesystem::path> files;

		if (recursive)
		{
			for (auto& file : std::filesystem::recursive_directory_iterator(directory, code))
			{
				files.push_back(file.path());
			}
		}
		else
		{
			for (auto& file : std::filesystem::directory_iterator(directory, code))
			{
				files.push_back(file.path());
			}
		}

		return files;
	}
}
