# Official Typst Rust core

This Apache-2.0 implementation is written against the official Typst 0.15.1
crates. No implementation from the previous driver is reused. Its C interface and JSON
schema are the fixed contracts in `include/typstcore/typstcore.h` and
`docs/core-abi.md`.

Compile diagnostics have a fixed order: errors first, then warnings. Positions
use zero-based source lines and Unicode scalar columns from Typst's `Lines` API.
Main-source diagnostic filenames are empty; other filenames are virtual paths
relative to their root. Metadata positions are source positions, not page
coordinates. Metadata is captured at successful compilation and retained across
edits and failed compilations, as is the renderable document. PDF export requires
successful compilation of the current source.
Metadata positions from other files are `null`, since the fixed position schema
has no filename and cannot describe an editor jump into another source.

Highlight kinds are the exact official `Tag::css_class()` strings. In 0.15.1
these include `typ-key`, `typ-str`, `typ-num`, `typ-op`, and `typ-func`; the fixed
ABI document lists the same values.

Each session allocates its unique main file ID once. Official `FileId::unique`
does not intern its path: resolving `read("main.typ")` creates a different ID.
The core therefore also reserves the project path `main.typ` as an alias of the
memory source in both World accessors. This is necessary for in-memory self-read
and never falls back to a disk file at that path. Other project file reads are
denied when the root is empty. A nonempty root must name an existing directory.

Preview-package policy is checked before both file-store and filesystem-package
caches. Pass 1 never downloads packages, even when preview packages are enabled;
enabling them permits use of packages already installed in standard data/cache
directories. The `system-downloader` feature is disabled. Font discovery scans
the supplied paths in order, then system fonts, then the official embedded
fonts. Duplicate font files/face indexes from the path and system scans are
removed, and FontStore loads faces lazily.

Compile timestamps override the session's fixed timestamp; zero restores that
session default, or the system clock if no default was supplied. Time and file
stores are reset on every compile. Fingerprints hash page frames and fills and
are cache hints for this process, not persistent cryptographic identifiers.

Every C entry contains a panic boundary. Buffers and premultiplied RGBA8 images
carry their original Vec capacity and must be returned to the corresponding
free function. Repeated frees of the same cleared buffer/image slot and NULL
frees are safe; session handles must be freed exactly once. Callers must supply
valid, disjoint pointers and use each session on its owning worker thread.

The core uses official SystemFiles filesystem semantics: the project root
isolates virtual paths but is not a symlink sandbox. It is intended for trusted
local projects. Resource exhaustion and invalid C pointers are outside Rust's
unwind recovery guarantee.

Verification commands:

```sh
cargo build --release --manifest-path src/core/Cargo.toml
cargo test --manifest-path src/core/Cargo.toml
nm -g --defined-only src/core/target/release/libtypst_core.a | rg 'typstcore_'
```
