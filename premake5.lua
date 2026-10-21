
dependencies = {
    basePath = "deps"
}

function dependencies.load()
    dir = path.join(dependencies.basePath, "premake/*.lua")
    deps = os.matchfiles(dir)

    for i, dep in pairs(deps) do
        dep = dep:gsub(".lua", "")
        require(dep)
    end
end

function dependencies.imports()
    for i, proj in pairs(dependencies) do
        if type(i) == 'number' then
            proj.import()
        end
    end
end

function dependencies.projects()
    for i, proj in pairs(dependencies) do
        if type(i) == 'number' then
            proj.project()
        end
    end
end

dependencies.load()

workspace "competitive-pluto-launcher"
    startproject "competitive-pluto-launcher"
    location "./build"
    objdir "%{wks.location}/obj"
    targetdir "%{wks.location}/bin/%{cfg.platform}/%{cfg.buildcfg}"

    configurations { "Debug", "Release" }
    language "C++"
    cppdialect "C++23"
    architecture "x86"
    systemversion "latest"
    symbols "On"
    staticruntime "On"
    warnings "Extra"
    characterset "ASCII"

    filter "configurations:Release"
        optimize "Size"
        buildoptions { "/GL" }
        linkoptions { "/LTCG" }
        defines { "NDEBUG" }
    filter {}

    filter "configurations:Debug"
        optimize "Debug"
        defines { "DEBUG", "_DEBUG" }
    filter {}

project "competitive-pluto-launcher"
    kind "WindowedApp"
    language "C++"

    pchheader "std_include.hpp"
    pchsource "src/std_include.cpp"

    files { "./src/**.rc", "./src/**.hpp", "./src/**.cpp", "./src/resources/**.*" }
    includedirs { "./src", "%{prj.location}/src" }
    resincludedirs { "$(ProjectDir)src" }

    dependencies.imports()

group "Dependencies"
    dependencies.projects()