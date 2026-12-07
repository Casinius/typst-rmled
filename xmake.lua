-- Unified build for Typst Studio.
-- Rust/CXX driver, C++ driver, RmlUi frontend, and native deps in one graph.
--   xmake
--   xmake run typst_rmlui
set_project("typst-studio")
set_version("0.1.0")
set_languages("c++20")
add_rules("mode.debug", "mode.release")

local project_dir = os.projectdir()
local driver_dir = path.join(project_dir, "src/driver")
local rust_dir = path.join(driver_dir, "rust")
local rust_target = path.join(rust_dir, "target")
local rust_manifest = path.join(rust_dir, "Cargo.toml")
local app_dir = path.join(project_dir, "src/app")
local backend_dir = path.join(project_dir, "third_party/rmlui_backend")

add_requires("rmlui 6.3", {configs = {freetype = true}})
add_requires("libsdl2 2.32.10")
add_requires("libsdl2_image 2.8.8")
-- System curl/archive are already required by the driver and avoid rebuilding
-- their TLS/compression dependency trees.
add_requires("libcurl", {system = true})
add_requires("libarchive", {system = true})

-- Cargo builds the staticlib and the CXX bridge glue. build.rs writes the
-- generated header to $CARGO_TARGET_DIR/cxxbridge/include.
target("typstdriver_rust")
    set_kind("phony")
    on_build(function (target)
        local envs = {CARGO_TARGET_DIR = rust_target}
        os.execv("cargo", {
            "build", "--release", "--locked",
            "--manifest-path", rust_manifest
        }, {envs = envs})
    end)
    on_clean(function (target)
        os.tryrm(rust_target)
    end)

target("typstdriver")
    set_kind("static")
    set_policy("build.fence", true)
    add_files(path.join(driver_dir, "*.cpp"))
    add_includedirs(path.join(project_dir, "include"), {public = true})
    add_includedirs(
        driver_dir,
        path.join(rust_target, "cxxbridge/include")
    )
    add_deps("typstdriver_rust")
    add_packages("libcurl", "libarchive")
    add_linkdirs(path.join(rust_target, "release"))
    add_links("typstdriver_rs")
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
    add_packages("rmlui", "libsdl2", "libsdl2_image", "libcurl", "libarchive")
    add_deps("typstdriver")
    add_links("rmlui", "rmlui_debugger")
    if is_plat("linux") then
        add_syslinks("GL", "pthread", "dl", "m")
    elseif is_plat("macosx") then
        add_frameworks("OpenGL", "Cocoa")
        add_syslinks("pthread")
    end

target("typstdriver_smoke")
    set_kind("binary")
    add_files(path.join(project_dir, "tests/driver_smoke.cpp"))
    add_includedirs(path.join(project_dir, "include"))
    add_deps("typstdriver")
    add_packages("libcurl", "libarchive")
    add_linkdirs(path.join(rust_target, "release"))
    add_links("typstdriver_rs")
    if is_plat("linux") then
        add_syslinks("pthread", "dl", "m")
    elseif is_plat("macosx") then
        add_syslinks("pthread")
    end