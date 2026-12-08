/*
 * Typst Studio core C ABI.
 * SPDX-License-Identifier: Apache-2.0
 *
 * The ABI is intentionally narrow: UTF-8 in, UTF-8/JSON or raw RGBA out,
 * explicit ownership. Structured results are versioned JSON documents; their
 * schemas are documented in docs/core-abi.md.
 */
#ifndef TYPSTCORE_TYPSTCORE_H
#define TYPSTCORE_TYPSTCORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct TypstCoreSession TypstCoreSession;

/* Allocated by the core, released with typstcore_buf_free. `cap` is required
 * for deallocation and is set by every producer. */
typedef struct TypstCoreBuf {
    uint8_t* data;
    size_t len;
    size_t cap;
} TypstCoreBuf;

/* Tightly packed RGBA8, premultiplied alpha. */
typedef struct TypstCoreImage {
    uint32_t width;
    uint32_t height;
    uint8_t* data;
    size_t len;
    size_t cap;
} TypstCoreImage;

enum TypstCoreStatus {
    TYPSTCORE_OK = 0,
    TYPSTCORE_INVALID_ARGUMENT = 1,
    TYPSTCORE_INVALID_STATE = 2,
    TYPSTCORE_IO = 3,
    TYPSTCORE_PANIC = 4
};

/* root_utf8 is the project directory (not a file); NULL/empty means an unsaved
 * document with no relative filesystem imports. options_json may be NULL or
 * "{}"; recognized keys: allowPreviewPackages (bool), fontPaths (array of
 * strings), fixedTimestamp (integer unix seconds).
 * Returns NULL on failure and fills error when non-NULL. */
TypstCoreSession* typstcore_session_new(
    const char* root_utf8,
    const char* options_json,
    TypstCoreBuf* error);

void typstcore_session_free(TypstCoreSession* session);

int32_t typstcore_set_source(
    TypstCoreSession* session,
    const uint8_t* utf8,
    size_t len,
    TypstCoreBuf* error);

/* timestamp is unix seconds, or 0 for the current system date.
 * Always returns TYPSTCORE_OK for a Typst compile failure; inspect
 * `success` and `diagnostics` in the JSON. A previous successful document is
 * retained for rendering. */
int32_t typstcore_compile(
    TypstCoreSession* session,
    int64_t timestamp,
    TypstCoreBuf* json,
    TypstCoreBuf* error);

int32_t typstcore_render_page(
    TypstCoreSession* session,
    size_t page,
    double pixels_per_point,
    TypstCoreImage* image,
    TypstCoreBuf* error);

int32_t typstcore_page_svg(
    TypstCoreSession* session,
    size_t page,
    TypstCoreBuf* svg,
    TypstCoreBuf* error);

int32_t typstcore_export_pdf(
    TypstCoreSession* session,
    const char* path_utf8,
    TypstCoreBuf* error);

int32_t typstcore_metadata(
    TypstCoreSession* session,
    TypstCoreBuf* json,
    TypstCoreBuf* error);

/* Stateless syntax highlighting. Byte offsets refer to the UTF-8 input. */
int32_t typstcore_highlight(
    const uint8_t* utf8,
    size_t len,
    TypstCoreBuf* json,
    TypstCoreBuf* error);

int32_t typstcore_typst_version(TypstCoreBuf* version);

/* Returns 1 for this ABI revision. */
uint32_t typstcore_abi_version(void);

void typstcore_buf_free(TypstCoreBuf* buf);
void typstcore_image_free(TypstCoreImage* image);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* TYPSTCORE_TYPSTCORE_H */