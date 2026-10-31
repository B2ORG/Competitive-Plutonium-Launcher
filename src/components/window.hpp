#pragma once

namespace window
{
	extern HWND window_handle;
	extern LPDIRECT3DDEVICE9 device;

	using render_callback_t = std::function<void()>;

	bool create(const wchar_t* title, int width, int height);
	void run(const render_callback_t& render_ui);
	void destroy();

	void minimize();
	void close();

	void set_draggable_region(int height, int buttons_x);
}
