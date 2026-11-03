#pragma once

#define WIN32_LEAN_AND_MEAN

#include <cassert>
#include <windows.h>
#include <algorithm>
#include <format>
#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <map>
#include <sstream>
#include <cstdio>
#include <filesystem>
#include <winternl.h>
#include <intrin.h>
#include <cstddef>
#include <functional>
#include <chrono>
#include <mutex>
#include <fstream>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <random>
#include <array>
#include <unordered_set>
#include <atomic>
#include <ShlObj.h>
#include <shellapi.h>

// video loading
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

using namespace std::chrono_literals;

#ifdef max
#undef max
#endif

#ifdef min
#undef min
#endif

#include <windowsx.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")

// http
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "normaliz.lib")
#pragma comment(lib, "secur32.lib")

// video loading
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")

// submodules
#include <curl/curl.h>
#include <rapidjson/document.h>
#include <rapidjson/istreamwrapper.h>
#include <rapidjson/ostreamwrapper.h>
#include <rapidjson/writer.h>

#include <d3d9.h>
#pragma comment(lib, "d3d9.lib")

#include <imgui.h>
#include <backends/imgui_impl_win32.h>
#include <backends/imgui_impl_dx9.h>

#include <zlib.h>

// stuff we'll need
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/crc32.hpp>
#include <utils/string.hpp>
#include <utils/json_struct.hpp>

#include <launcher.hpp>
#include <components/config.hpp>
