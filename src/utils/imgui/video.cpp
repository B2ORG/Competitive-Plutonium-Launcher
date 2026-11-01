#include <std_include.hpp>

#include "video.hpp"
#include "components/window.hpp"

namespace video
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		bool open_reader(const uint8_t* data, const UINT size, ComPtr<IMFSourceReader>& reader,
			UINT32& width, UINT32& height, LONG& stride)
		{
			ComPtr<IStream> stream;
			stream.Attach(SHCreateMemStream(data, size));
			if (!stream) return false;

			ComPtr<IMFByteStream> byte_stream;
			if (FAILED(MFCreateMFByteStreamOnStream(stream.Get(), &byte_stream)))
			{
				return false;
			}

			ComPtr<IMFAttributes> byte_stream_attrs;
			if (SUCCEEDED(byte_stream.As(&byte_stream_attrs)))
			{
				byte_stream_attrs->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"video/mp4");
			}

			ComPtr<IMFAttributes> attrs;
			if (FAILED(MFCreateAttributes(&attrs, 1)))
			{
				return false;
			}

			attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

			if (FAILED(MFCreateSourceReaderFromByteStream(byte_stream.Get(), attrs.Get(), &reader)))
			{
				return false;
			}

			reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
			reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);

			ComPtr<IMFMediaType> requested;
			if (FAILED(MFCreateMediaType(&requested)))
			{
				return false;
			}

			requested->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
			requested->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);

			if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, requested.Get())))
			{
				return false;
			}

			ComPtr<IMFMediaType> current;
			if (FAILED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &current)))
			{
				return false;
			}

			if (FAILED(MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &width, &height)) || !width || !height)
			{
				return false;
			}

			stride = static_cast<LONG>(MFGetAttributeUINT32(current.Get(), MF_MT_DEFAULT_STRIDE, 0));
			if (stride == 0)
			{
				MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, width, &stride);
			}

			return true;
		}

		bool copy_frame(IMFSample* sample, const UINT32 width, const UINT32 height, const LONG stride,
			std::vector<uint8_t>& out)
		{
			ComPtr<IMFMediaBuffer> buffer;
			if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
			{
				return false;
			}

			ComPtr<IMF2DBuffer> buffer_2d;
			BYTE* scan = nullptr;
			LONG pitch = 0;
			bool locked_2d = false;

			if (SUCCEEDED(buffer.As(&buffer_2d)) && SUCCEEDED(buffer_2d->Lock2D(&scan, &pitch)))
			{
				locked_2d = true;
			}
			else
			{
				BYTE* raw = nullptr;
				if (FAILED(buffer->Lock(&raw, nullptr, nullptr)))
				{
					return false;
				}

				pitch = stride;
				scan = pitch < 0 ? raw + static_cast<size_t>(-pitch) * (height - 1) : raw;
			}

			const size_t row_bytes = static_cast<size_t>(width) * 4;
			out.resize(row_bytes * height);

			for (UINT32 y = 0; y < height; ++y)
			{
				memcpy(out.data() + y * row_bytes, scan + y * pitch, row_bytes);
			}

			if (locked_2d)
			{
				buffer_2d->Unlock2D();
			}
			else
			{
				buffer->Unlock();
			}

			return true;
		}
	}

	player::~player()
	{
		close();
	}

	bool player::open(const int resource_id)
	{
		close();

		const auto module = GetModuleHandleW(nullptr);
		const auto resource = FindResource(module, MAKEINTRESOURCE(resource_id), RT_RCDATA);
		if (!resource)
		{
			return false;
		}

		const auto loaded = LoadResource(module, resource);
		if (!loaded)
		{
			return false;
		}

		const auto data = LockResource(loaded);
		const auto size = SizeofResource(module, resource);
		if (!data || size == 0)
		{
			return false;
		}

		this->stop_ = false;
		this->ready_ = false;
		this->finished_ = false;
		this->has_frame_ = false;
		this->thread_ = std::thread(&player::decode_thread, this, static_cast<const uint8_t*>(data), static_cast<unsigned int>(size));

		return true;
	}

	void player::close()
	{
		this->stop_ = true;
		if (this->thread_.joinable())
		{
			this->thread_.join();
		}

		if (this->texture_)
		{
			this->texture_->Release();
			this->texture_ = nullptr;
		}

		this->texture_info_ = {};
		this->pending_.clear();
		this->has_frame_ = false;
		this->ready_ = false;
	}

	bool player::finished() const
	{
		return this->finished_;
	}

	const images::texture_t& player::update()
	{
		if (!this->ready_ || !window::device)
		{
			return this->texture_info_;
		}

		const UINT w = static_cast<UINT>(this->width_.load());
		const UINT h = static_cast<UINT>(this->height_.load());

		if (!this->texture_)
		{
			if (FAILED(window::device->CreateTexture(w, h, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &texture_, nullptr)))
			{
				this->texture_ = nullptr;
				return this->texture_info_;
			}
		}

		std::lock_guard lock(mutex_);
		if (!has_frame_)
		{
			return this->texture_info_;
		}

		D3DLOCKED_RECT locked{};
		if (SUCCEEDED(this->texture_->LockRect(0, &locked, nullptr, 0)))
		{
			const size_t row_bytes = static_cast<size_t>(w) * 4;

			for (UINT y = 0; y < h; ++y)
			{
				memcpy(static_cast<uint8_t*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch,
					this->pending_.data() + y * row_bytes, row_bytes);
			}

			this->texture_->UnlockRect(0);
			this->has_frame_ = false;
			this->texture_info_ = { (ImTextureID)(intptr_t)texture_, static_cast<int>(w), static_cast<int>(h) };
		}

		return this->texture_info_;
	}

	void player::decode_thread(const uint8_t* data, const unsigned int size)
	{
		using clock = std::chrono::steady_clock;

		const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		const bool mf_started = SUCCEEDED(MFStartup(MF_VERSION));

		{
			ComPtr<IMFSourceReader> reader;
			UINT32 width = 0;
			UINT32 height = 0;
			LONG stride = 0;

			if (mf_started && open_reader(data, size, reader, width, height, stride))
			{
				this->width_ = static_cast<int>(width);
				this->height_ = static_cast<int>(height);
				this->ready_ = true;

				std::vector<uint8_t> local;
				bool started = false;
				clock::time_point start{};
				LONGLONG base = 0;

				while (!this->stop_)
				{
					DWORD flags = 0;
					LONGLONG timestamp = 0;
					ComPtr<IMFSample> sample;

					const auto hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr,
						&flags, &timestamp, &sample);
					const bool done = FAILED(hr) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR));

					if (sample)
					{
						if (!started)
						{
							start = clock::now();
							base = timestamp;
							started = true;
						}

						const auto due = start + std::chrono::nanoseconds((timestamp - base) * 100);
						while (!this->stop_)
						{
							const auto now = clock::now();
							if (now >= due)
							{
								break;
							}

							std::this_thread::sleep_for(std::min<clock::duration>(due - now, std::chrono::milliseconds(5)));
						}

						if (!this->stop_ && copy_frame(sample.Get(), width, height, stride, local))
						{
							std::lock_guard lock(this->mutex_);
							this->pending_.swap(local);
							this->has_frame_ = true;
						}
					}

					if (done)
					{
						break;
					}
				}
			}
			else
			{
			#ifdef DEBUG
				printf("video: failed to open the video (missing codec or unsupported format?)\n");
			#endif
			}
		}

		if (mf_started)
		{
			MFShutdown();
		}

		if (SUCCEEDED(com))
		{
			CoUninitialize();
		}

		this->finished_ = true;
	}
}
