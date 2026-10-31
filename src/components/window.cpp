#include <std_include.hpp>

#include "window.hpp"
#include "resource.hpp"

#include <utils/image.hpp>
#include <utils/imgui/fonts.hpp>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace window
{
	HWND window_handle{};
	LPDIRECT3DDEVICE9 device{};

	namespace
	{
		WNDCLASSEXW window_class{};

		LPDIRECT3D9 d3d{};
		D3DPRESENT_PARAMETERS present_params{};

		std::vector<LPDIRECT3DTEXTURE9> textures{};

		bool device_lost = false;
		bool running = false;

		int caption_height = 0;
		int caption_buttons_x = 0;

		void reset_device()
		{
			ImGui_ImplDX9_InvalidateDeviceObjects();

			const auto result = device->Reset(&present_params);
			if (result == D3DERR_INVALIDCALL)
			{
				IM_ASSERT(0);
			}

			ImGui_ImplDX9_CreateDeviceObjects();
		}

		bool create_device(HWND handle)
		{
			d3d = Direct3DCreate9(D3D_SDK_VERSION);
			if (!d3d)
			{
				return false;
			}

			ZeroMemory(&present_params, sizeof(present_params));
			present_params.Windowed = TRUE;
			present_params.SwapEffect = D3DSWAPEFFECT_DISCARD;
			present_params.BackBufferFormat = D3DFMT_UNKNOWN;
			present_params.EnableAutoDepthStencil = TRUE;
			present_params.AutoDepthStencilFormat = D3DFMT_D16;
			present_params.PresentationInterval = D3DPRESENT_INTERVAL_ONE;

			const auto result = d3d->CreateDevice(
				D3DADAPTER_DEFAULT,
				D3DDEVTYPE_HAL,
				handle,
				D3DCREATE_HARDWARE_VERTEXPROCESSING,
				&present_params,
				&device);

			if (FAILED(result))
			{
				d3d->Release();
				d3d = nullptr;
				return false;
			}

			return true;
		}

		void cleanup_device()
		{
			for (auto* tex : textures)
			{
				tex->Release();
			}
			textures.clear();

			if (device)
			{
				device->Release();
				device = nullptr;
			}

			if (d3d)
			{
				d3d->Release();
				d3d = nullptr;
			}
		}

		LRESULT CALLBACK wnd_proc(HWND handle, UINT msg, WPARAM wparam, LPARAM lparam)
		{
			if (ImGui_ImplWin32_WndProcHandler(handle, msg, wparam, lparam))
			{
				return true;
			}

			switch (msg)
			{
			case WM_NCCALCSIZE:
				if (wparam)
				{
					// Returning 0 removes the native frame/title bar entirely.
					if (IsZoomed(handle))
					{
						// A maximized window overhangs the monitor; clamp it to the work area.
						MONITORINFO mi{ sizeof(mi) };
						GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &mi);
						reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam)->rgrc[0] = mi.rcWork;
					}
					return 0;
				}
				break;

			case WM_GETMINMAXINFO:
			{
				auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
				info->ptMinTrackSize.x = 800;
				info->ptMinTrackSize.y = 500;
				return 0;
			}

			case WM_NCHITTEST:
			{
				POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
				ScreenToClient(handle, &pt);

				RECT rc{};
				GetClientRect(handle, &rc);

				if (!IsZoomed(handle))
				{
					constexpr int border = 6;
					const bool left = pt.x < border;
					const bool right = pt.x >= rc.right - border;
					const bool top = pt.y < border;
					const bool bottom = pt.y >= rc.bottom - border;

					if (top && left) return HTTOPLEFT;
					if (top && right) return HTTOPRIGHT;
					if (bottom && left) return HTBOTTOMLEFT;
					if (bottom && right) return HTBOTTOMRIGHT;
					if (left) return HTLEFT;
					if (right) return HTRIGHT;
					if (top) return HTTOP;
					if (bottom) return HTBOTTOM;
				}

				if (pt.y < caption_height && pt.x < caption_buttons_x)
				{
					return HTCAPTION;
				}

				return HTCLIENT;
			}

			case WM_SIZE:
				if (device && wparam != SIZE_MINIMIZED)
				{
					present_params.BackBufferWidth = LOWORD(lparam);
					present_params.BackBufferHeight = HIWORD(lparam);
					device_lost = true;
				}
				return 0;

			case WM_SYSCOMMAND:
				// disable ALT application menu
				if ((wparam & 0xFFF0) == SC_KEYMENU)
				{
					return 0;
				}
				break;

			case WM_DESTROY:
				PostQuitMessage(0);
				return 0;

			case WM_CLOSE:
				DestroyWindow(handle);
				return 0;
			}

			return DefWindowProcW(handle, msg, wparam, lparam);
		}
	}

	bool create(const wchar_t* title, const int width, const int height)
	{
		window_class = {
			sizeof(WNDCLASSEXW), CS_CLASSDC, wnd_proc, 0L, 0L,
			GetModuleHandleW(nullptr), nullptr, nullptr, nullptr, nullptr,
			L"imgui_window_class", nullptr
		};

		RegisterClassExW(&window_class);

		const auto scr_width = GetSystemMetrics(SM_CXSCREEN);
		const auto scr_height = GetSystemMetrics(SM_CYSCREEN);

		int x = (scr_width - width) / 2;
		int y = (scr_height - height) / 2;

		constexpr auto style = WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU;
		window_handle = CreateWindowW(
			window_class.lpszClassName, title,
			style, x, y, width, height,
			nullptr, nullptr, window_class.hInstance, nullptr);

		if (!window_handle)
		{
			UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
			return false;
		}

		if (!create_device(window_handle))
		{
			DestroyWindow(window_handle);
			UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
			return false;
		}

		ShowWindow(window_handle, SW_SHOWDEFAULT);
		UpdateWindow(window_handle);

		IMGUI_CHECKVERSION();
		ImGui::CreateContext();

		// nuke imgui.ini
		auto& io = ImGui::GetIO();
		io.IniFilename = nullptr;

		// custom fonts
		fonts::init();
		ImGui::StyleColorsDark();

		ImGui_ImplWin32_Init(window_handle);
		ImGui_ImplDX9_Init(device);

		return true;
	}

	void run(const render_callback_t& render_ui)
	{
		running = true;
		MSG msg{};

		while (running)
		{
			while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
			{
				TranslateMessage(&msg);
				DispatchMessageW(&msg);

				if (msg.message == WM_QUIT)
				{
					running = false;
				}
			}

			if (!running)
			{
				break;
			}

			if (device_lost)
			{
				reset_device();
				device_lost = false;
			}

			ImGui_ImplDX9_NewFrame();
			ImGui_ImplWin32_NewFrame();
			ImGui::NewFrame();

			if (render_ui)
			{
				render_ui();
			}

			ImGui::EndFrame();

			device->SetRenderState(D3DRS_ZENABLE, FALSE);
			device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
			device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

			constexpr D3DCOLOR clear_color = D3DCOLOR_RGBA(0, 0, 0, 255);
			device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, clear_color, 1.0f, 0);

			if (SUCCEEDED(device->BeginScene()))
			{
				ImGui::Render();
				ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
				device->EndScene();
			}

			const auto result = device->Present(nullptr, nullptr, nullptr, nullptr);
			if (result == D3DERR_DEVICELOST && device->TestCooperativeLevel() == D3DERR_DEVICENOTRESET)
			{
				device_lost = true;
			}
		}
	}

	void destroy()
	{
		ImGui_ImplDX9_Shutdown();
		ImGui_ImplWin32_Shutdown();
		ImGui::DestroyContext();

		cleanup_device();

		if (window_handle)
		{
			DestroyWindow(window_handle);
			window_handle = nullptr;
		}

		UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
	}

	void minimize()
	{
		ShowWindow(window_handle, SW_MINIMIZE);
	}

	void close()
	{
		PostMessageW(window_handle, WM_CLOSE, 0, 0);
	}

	void set_draggable_region(const int height, const int buttons_x)
	{
		caption_height = height;
		caption_buttons_x = buttons_x;
	}
}
