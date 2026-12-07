# xmake unified build verification

Date: 2026-12-07
Host: Linux x86_64, xmake 3.1.2

The repository has no project CMake files. `xmake.lua` builds, in one graph:

- `src/driver/rust` via Cargo (Typst compiler + CXX bridge);
- `typstdriver` (Qt-free C++ static library);
- RmlUi 6.3, SDL2 2.32.10, SDL2_image 2.8.8 from xmake-repo;
- the vendored SDL/GL3 backend under `third_party/rmlui_backend`;
- `typst_rmlui` and `typstdriver_smoke`.

This host has a broken cmake shim first in PATH, so xmake package
installation used `/usr/bin/cmake`:

```sh
PATH=/usr/bin:$PATH xmake f -m release
PATH=/usr/bin:$PATH xmake
```

Results:

```text
configure exit 0
build exit 0
build/linux/x86_64/release/typst_rmlui
build/linux/x86_64/release/typstdriver_smoke

xmake run typstdriver_smoke
exit 0
PASS: compile, render, UTF-16 edits, SVG, PNG, diagnostics, and retained document

xmake run typst_rmlui --self-test
exit 0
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

xmake run typst_rmlui --screenshot /tmp/opencode/typst-studio-xmake.png
exit 0
PNG 1440x900

xmake run typst_rmlui --demo /tmp/opencode/broken.typ --screenshot /tmp/opencode/typst-studio-broken.png
exit 0
PNG 1440x900, Diagnostics selected, 2 errors, no preview

ldd build/linux/x86_64/release/typst_rmlui | rg -i qt
no matches (exit 1)
```

Screenshots in this directory:

- `typst-ui-final.png` — normal two-page document.
- `typst-ui-diagnostics.png` — first-compile failure with Diagnostics selected.

The application links the Rust archive and system libcurl/libarchive;
RmlUi, SDL2, and SDL2_image are xmake packages. It is Qt-free.