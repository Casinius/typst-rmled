use std::env;
use std::fs;
use std::path::{Path, PathBuf};

fn find_bridge_header(directory: &Path) -> Option<PathBuf> {
    for entry in fs::read_dir(directory).expect("read generated CXX directory") {
        let path = entry.expect("read generated CXX entry").path();
        if path.ends_with("src/bridge.rs.h") {
            return Some(path);
        }
        if path.is_dir()
            && let Some(header) = find_bridge_header(&path)
        {
            return Some(header);
        }
    }
    None
}

fn main() {
    cxx_build::bridge("src/bridge.rs")
        .std("c++20")
        .include("src")
        .include("../../../include")
        .include("..")
        .compile("typstdriver_cxx");

    let manifest = PathBuf::from(env::var_os("CARGO_MANIFEST_DIR").expect("manifest directory"));
    let target = env::var_os("CARGO_TARGET_DIR")
        .map(PathBuf::from)
        .map(|path| {
            if path.is_absolute() {
                path
            } else {
                env::current_dir()
                    .expect("Cargo working directory")
                    .join(path)
            }
        })
        .unwrap_or_else(|| manifest.join("target"));
    let out = PathBuf::from(env::var_os("OUT_DIR").expect("build output directory"));
    let generated = out.join("cxxbridge");
    let bridge = find_bridge_header(&generated).expect("generated src/bridge.rs.h");
    let include = target.join("cxxbridge/include");
    let bridge_destination = include.join("typstdriver_rs/src/bridge.rs.h");
    fs::create_dir_all(bridge_destination.parent().unwrap())
        .expect("create bridge include directory");
    fs::copy(bridge, bridge_destination).expect("copy generated bridge header");
    fs::create_dir_all(include.join("rust")).expect("create CXX include directory");
    fs::copy(
        generated.join("include/rust/cxx.h"),
        include.join("rust/cxx.h"),
    )
    .expect("copy CXX support header");

    println!("cargo:rerun-if-changed=src/bridge.rs");
    println!("cargo:rerun-if-changed=../typstdriver_logger_p.h");
    println!("cargo:rerun-if-changed=../typstdriver_packagemanager_p.h");
    println!("cargo:rerun-if-changed=../../../include/typstdriver");
    println!("cargo:rerun-if-env-changed=CARGO_TARGET_DIR");
}
