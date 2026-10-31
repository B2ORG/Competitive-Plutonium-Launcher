#pragma once

#include "images.hpp"

namespace video
{
	class player
	{
	public:
		player() = default;
		~player();

		player(const player&) = delete;
		player& operator=(const player&) = delete;

		bool open(int resource_id);
		void close();
		const images::texture_t& update();

		bool finished() const;

	private:
		void decode_thread(const uint8_t* data, unsigned int size);

		std::thread thread_;
		std::atomic<bool> stop_{ false };
		std::atomic<bool> ready_{ false };
		std::atomic<bool> finished_{ false };
		std::atomic<int> width_{ 0 };
		std::atomic<int> height_{ 0 };

		std::mutex mutex_;
		std::vector<uint8_t> pending_;
		bool has_frame_ = false;

		LPDIRECT3DTEXTURE9 texture_ = nullptr;
		images::texture_t texture_info_{};
	};
}
