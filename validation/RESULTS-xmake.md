# xmake unified build verification

Date: 2026-12-08
Host: Linux x86_64, xmake 3.1.2, Rust 1.99, GNU C++ 16.2

The repository has no project CMake files. `xmake.lua` builds, in one graph:

- `src/core` via Cargo (official Typst 0.15.1 crates + typst-kit, Apache-2.0);
- the narrow C ABI and `src/core-cpp` C++ facade;
- RmlUi 6.3, SDL2 2.32.10, SDL2_image 2.8.8, nlohmann/json from xmake-repo;
- the vendored SDL/GL3 backend under `third_party/rmlui_backend`;
- `typst_rmlui` and `typstcore_smoke`.

This host has a broken cmake shim first in PATH, so xmake package
installation used `/usr/bin/cmake`:

```sh
PATH=/usr/bin:$PATH xmake f -m release
PATH=/usr/bin:$PATH xmake
```

## Rust core

```text
cargo check --tests --manifest-path src/core/Cargo.toml    exit 0
cargo test --manifest-path src/core/Cargo.toml              exit 0
  10 unit tests + 9 integration tests passed
cargo build --release --manifest-path src/core/Cargo.toml   exit 0
nm -g --defined-only src/core/target/release/libtypst_core.a | rg typstcore_
  13 exported ABI symbols, no apply_edit
```

Coverage includes compile/render/SVG/PDF/metadata, retained document and
export rejection after failure, timestamp overrides, preview-package cache
denial, NoDownloader, unique main identity/in-memory self-read, empty-root
include denial, project file reload, diagnostics ordering, UTF-8 highlighting,
invalid page/scale, FFI lifetime and invalid arguments.

## C++ facade and app

```text
xmake build typstcore_smoke                               exit 0
xmake run typstcore_smoke                                 exit 0
  PASS: demo compilation, pages, RGBA rendering, SVG, metadata, and PDF export
  PASS: failed compile diagnostics, retained rendering, and rejected PDF export
  PASS: syntax highlighting, Typst version, and ABI version

xmake build typst_rmlui                                   exit 0
xmake run typst_rmlui --self-test                         exit 0
  PASS: initial asynchronous compilation, 2 pages
  PASS: editor polling, debounce and generation 1 -> 2
  PASS: toolbar insertion preserves Unicode selection
  PASS: zoom button rerenders without recompilation
  PASS: diagnostic failure retains previous preview
  PASS: glReadPixels / IMG_SavePNG (1440x900)
  PASS: PDF export
  PASS: initial compilation failure selects Diagnostics and reports no preview
  PASS: failure without diagnostics reports no preview
  PASS: all self-tests

xmake run typst_rmlui --screenshot /tmp/opencode/final-normal2.png
xmake run typst_rmlui --demo /tmp/opencode/broken.typ --screenshot /tmp/opencode/final-broken.png
  both exit 0, PNG 1440x900
```

`ldd build/linux/x86_64/release/typst_rmlui | rg -i qt` has no matches.
The application links the new Rust core and no longer links the old
former driver or libcurl/libarchive.

## Screenshots

- `typst-ui-final.png` — highlighted source, preview, outline.
- `typst-ui-highlight.png` — dedicated syntax coverage sample.
- `typst-ui-diagnostics.png` — first-compile failure with Diagnostics selected.

The editor uses a transparent textarea over an official-Tag highlight layer.
Spaces are emitted as `&#160;` so RmlUi does not collapse them at span
boundaries; LF is emitted as `<br/>`.