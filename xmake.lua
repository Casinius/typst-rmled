-- Typst Studio: one xmake graph for the Rust core, C ABI facade, and RmlUi app.
--   xmake
--   xmake run typst_rmlui
set_project("typst-studio")
set_version("0.1.0")
set_languages("c++20")
add_rules("mode.debug", "mode.release")

local project_dir = os.projectdir()
local core_dir = path.join(project_dir, "src/core")
local core_target = path.join(core_dir, "target")
local core_manifest = path.join(core_dir, "Cargo.toml")
local app_dir = path.join(project_dir, "src/app")
local backend_dir = path.join(project_dir, "third_party/rmlui_backend")

add_requires("rmlui 6.3", {configs = {freetype = true}})
add_requires("libsdl2 2.32.10")
add_requires("libsdl2_image 2.8.8")
add_requires("nlohmann_json v3.12.0")

-- Cargo builds the Typst core staticlib. The ABI is the only Rust/C++ boundary.
target("typstcore_rust")
    set_kind("phony")
    on_build(function (target)
        os.execv("cargo", {
            "build", "--release", "--locked",
            "--manifest-path", core_manifest
        }, {envs = {CARGO_TARGET_DIR = core_target}})
    end)
    on_clean(function (target)
        os.tryrm(core_target)
    end)

target("typstcore_cpp")
    set_kind("static")
    set_policy("build.fence", true)
    add_files(path.join(project_dir, "src/core-cpp/*.cpp"))
    add_includedirs(path.join(project_dir, "include"), {public = true})
    add_includedirs(path.join(project_dir, "src/core-cpp"))
    add_packages("nlohmann_json")
    add_deps("typstcore_rust")
    add_linkdirs(path.join(core_target, "release"))
    add_links("typst_core")
    if is_plat("linux") then
        add_syslinks("pthread", "dl", "m")
    elseif is_plat("macosx") then
        add_syslinks("pthread")
    end

target("typst_rmlui")
    set_kind("binary")
    set_policy("build.fence", true)
    add_files(path.join(app_dir, "*.cpp"))
    add_files(path.join(backend_dir, "*.cpp"))
    add_includedirs(
        app_dir,
        backend_dir,
        path.join(project_dir, "include")
    )
    add_defines(
        "RMLUI_SDL_VERSION_MAJOR=2",
        'TYPST_RMLUI_ASSET_DIR="' .. path.join(project_dir, "assets") .. '"',
        'TYPST_RMLUI_DEMO_DIR="' .. path.join(project_dir, "demo") .. '"'
    )
    add_packages("rmlui", "libsdl2", "libsdl2_image")
    on_load(function (target)
        -- xmake 3.1 occasionally drops sysincludedirs after a clean reconfigure;
        -- add the package headers explicitly so the SDL/GL3 backend sees them.
        for _, name in ipairs({"rmlui", "libsdl2", "libsdl2_image"}) do
            local pkg = target:pkg(name)
            if pkg then
                local inc = path.join(pkg:installdir(), "include")
                target:add("sysincludedirs", inc)
                target:add("sysincludedirs", path.join(inc, "SDL2"))
            end
        end
    end)
    add_deps("typstcore_cpp")
    add_linkdirs(path.join(core_target, "release"))
    add_links("typst_core", "rmlui", "rmlui_debugger")
    if is_plat("linux") then
        add_syslinks("GL", "pthread", "dl", "m")
    elseif is_plat("macosx") then
        add_frameworks("OpenGL", "Cocoa")
        add_syslinks("pthread")
    end

target("typstcore_smoke")
    set_kind("binary")
    add_files(path.join(project_dir, "tests/core_smoke.cpp"))
    add_defines('TYPSTCORE_PROJECT_DIR="' .. project_dir .. '"')
    add_deps("typstcore_cpp")
    add_linkdirs(path.join(core_target, "release"))
    add_links("typst_core")
    if is_plat("linux") then
        add_syslinks("pthread", "dl", "m")
    elseif is_plat("macosx") then
        add_syslinks("pthread")
    end