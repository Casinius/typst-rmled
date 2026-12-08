# typstcore ABI 0.1

`include/typstcore/typstcore.h` is the only binary boundary. Strings are UTF-8.
Structured results are JSON with the schemas below. Unknown keys are ignored by
the C++ facade.

## `typstcore_compile`

```json
{
  "success": true,
  "pages": [
    {
      "pageNumber": 1,
      "widthPoints": 595.2756,
      "heightPoints": 841.8898,
      "fingerprint": 123456789
    }
  ],
  "diagnostics": [
    {
      "severity": "error",
      "message": "unclosed delimiter",
      "file": "main.typ",
      "range": {
        "startLine": 0,
        "startColumn": 0,
        "endLine": 0,
        "endColumn": 1
      },
      "hints": ["..."]
    }
  ]
}
```

- `severity`: `warning` or `error`.
- `range` may be `null` when no source position is available.
- `file` is empty for the in-memory main source and root-relative for other
  project files. The frontend maps empty to its open file name.
- A compile failure still returns status `TYPSTCORE_OK` with `success: false`,
  no pages, and both errors and warnings. The previous successful document and
  metadata snapshot remain available for rendering/metadata, but `export_pdf`
  returns `TYPSTCORE_INVALID_STATE` until the current source compiles.
- Page indexes used by `render_page`/`page_svg` are zero-based. `pageNumber` is
  the one-based Typst document page number.

## `typstcore_metadata`

```json
{
  "fingerprint": 123456789,
  "outline": [
    {
      "level": 1,
      "title": "Introduction",
      "position": { "line": 0, "column": 0 }
    }
  ],
  "labels": [
    {
      "name": "intro",
      "position": null
    }
  ]
}
```

## `typstcore_highlight`

```json
{
  "spans": [
    { "start": 0, "end": 3, "kind": "keyword" },
    { "start": 4, "end": 8, "kind": "string" }
  ]
}
```

- `start`/`end` are UTF-8 byte offsets, end exclusive.
- `kind` is the official `typst_syntax::Tag::css_class()` value, for example
  `typ-comment`, `typ-key`, `typ-str`, `typ-num`, `typ-heading`, `typ-strong`,
  `typ-emph`, `typ-raw`, `typ-label`, `typ-ref`, `typ-func`, `typ-op`,
  `typ-error`.
- The highlighter reports non-overlapping spans only; text outside spans uses
  the editor's default color.

## `typstcore_typst_version`

Plain UTF-8 string, for example `0.15.1`.

## `typstcore_abi_version`

Returns `1` for this revision.

## Error values

Functions returning `int32_t` return `TYPSTCORE_OK` or one of the statuses in
`typstcore.h`. On failure, `error` is filled with a UTF-8 message and must be
released with `typstcore_buf_free`. Out-params are always written; a successful
empty result is `{NULL, 0, 0}`. Buffers are length-delimited, not NUL-terminated.
Rust panics are caught at the ABI boundary and mapped to `TYPSTCORE_PANIC`.

The session is not thread-safe. Construct, use, and destroy it on one worker
thread. `render_page`/`page_svg`/`metadata` read the last successful document;
the current source must compile before `export_pdf` succeeds.