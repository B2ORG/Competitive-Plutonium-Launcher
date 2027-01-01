@echo off
setlocal
rem Run from a VS 2022 x86 developer prompt after building Release (for zlib).
pushd "%~dp0.."
if not exist build\manifest-tests mkdir build\manifest-tests
powershell.exe -NoProfile -ExecutionPolicy Bypass -File deps/archive/install.ps1
if errorlevel 1 exit /b 1
set "archive=build\archive\x86-windows-static"
cl /DLIBARCHIVE_STATIC /I%archive%\include /nologo /std:c++latest /EHsc /MT /utf-8 /MP /DCPL_MANIFEST_TOOLS /DRAPIDJSON_HAS_STDSTRING /DZLIB_CONST /DCURL_STATICLIB ^
 /Isrc /Ibuild/src /Ideps/curl/include /Ideps/imgui /Ideps/rapidjson/include /Ideps/zlib ^
 /Fobuild\manifest-tests\ /Febuild\manifest-tests\run.exe tests\manifest_tools_test.cpp ^
 src\components\manifest_tools.cpp src\components\manifest_install.cpp src\components\quarantine.cpp src\utils\tool_manifest.cpp src\components\localization.cpp ^
 src\utils\crc32.cpp src\utils\io.cpp src\utils\string.cpp src\utils\manifest_archive.cpp ^
 build\bin\Release\zlib.lib user32.lib /link /LTCG /LIBPATH:%archive%\lib archive.lib lzma.lib bz2.lib
if errorlevel 1 exit /b 1
build\manifest-tests\run.exe
set result=%errorlevel%
popd
exit /b %result%
