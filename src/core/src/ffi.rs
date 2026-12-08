// SPDX-License-Identifier: Apache-2.0
//! C ABI declared in `include/typstcore/typstcore.h`.
//!
//! # Safety
//! A non-null pointer supplied by the caller must be valid and correctly aligned
//! for its documented access. Input byte ranges and C strings must remain valid
//! for the call; output slots must be writable and must not alias other arguments.
//! A session must be a live handle returned here and used on its owning thread.
//! Free functions accept only allocations returned by this module, with their
//! original pointer, length, and capacity. Arbitrary pointers cannot be validated
//! at the ABI boundary. Output slots may be uninitialized, but previous returned
//! allocations must be freed before reusing their slots.

use std::ffi::{CStr, c_char};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::Path;
use std::{mem, ptr, slice, str};

use crate::{CoreError, CoreImage, Options, Session, highlight, typst_version};

const OK: i32 = 0;
const PANIC: i32 = 4;

/// Opaque session handle. Its layout is never accessed by C callers.
pub struct TypstCoreSession {
    session: Session,
}

#[repr(C)]
pub struct TypstCoreBuf {
    pub data: *mut u8,
    pub len: usize,
    pub cap: usize,
}

impl Default for TypstCoreBuf {
    fn default() -> Self {
        Self {
            data: ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }
}

impl TypstCoreBuf {
    fn from_vec(mut bytes: Vec<u8>) -> Self {
        if bytes.is_empty() {
            return Self::default();
        }
        let result = Self {
            data: bytes.as_mut_ptr(),
            len: bytes.len(),
            cap: bytes.capacity(),
        };
        mem::forget(bytes);
        result
    }
}

#[repr(C)]
pub struct TypstCoreImage {
    pub width: u32,
    pub height: u32,
    pub data: *mut u8,
    pub len: usize,
    pub cap: usize,
}

impl Default for TypstCoreImage {
    fn default() -> Self {
        Self {
            width: 0,
            height: 0,
            data: ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }
}

// Forget caught payloads: their destructors are user code and could panic again.
fn caught<T>(f: impl FnOnce() -> T) -> Result<T, ()> {
    catch_unwind(AssertUnwindSafe(f)).map_err(|payload| {
        mem::forget(payload);
    })
}

unsafe fn clear_buf(output: *mut TypstCoreBuf) {
    if !output.is_null() {
        // SAFETY: The caller provides a valid writable output slot. Writing does
        // not read the previous contents, which may be uninitialized.
        unsafe { output.write(TypstCoreBuf::default()) };
    }
}

unsafe fn write_error(error: *mut TypstCoreBuf, message: String) {
    if !error.is_null() {
        // SAFETY: The caller provides a writable error slot, disjoint from other
        // arguments; ownership of the new allocation transfers to that slot.
        unsafe { error.write(TypstCoreBuf::from_vec(message.into_bytes())) };
    }
}

unsafe fn panic_error(error: *mut TypstCoreBuf) {
    // Even error-message construction is inside a catch boundary.
    let _ = caught(|| unsafe {
        write_error(error, "Rust panic at the typstcore ABI boundary".into());
    });
}

unsafe fn boundary(error: *mut TypstCoreBuf, f: impl FnOnce() -> Result<(), CoreError>) -> i32 {
    match caught(|| {
        // SAFETY: Forwarded output slots satisfy the ABI pointer contract.
        unsafe { clear_buf(error) };
        match f() {
            Ok(()) => OK,
            Err(err) => {
                let status = err.status;
                // SAFETY: The error slot was cleared above and is writable.
                unsafe { write_error(error, err.message) };
                status
            }
        }
    }) {
        Ok(status) => status,
        Err(()) => {
            // SAFETY: The optional error slot has the same caller contract.
            unsafe { panic_error(error) };
            PANIC
        }
    }
}

unsafe fn source_text<'a>(utf8: *const u8, len: usize) -> Result<&'a str, CoreError> {
    if len > isize::MAX as usize {
        return Err(CoreError::invalid_argument("UTF-8 input is too long"));
    }
    if len == 0 {
        return Ok("");
    }
    if utf8.is_null() {
        return Err(CoreError::invalid_argument("UTF-8 input is NULL"));
    }
    // SAFETY: The caller supplies a readable range of `len` bytes for the call;
    // non-nullness and the slice length limit have been checked above.
    let bytes = unsafe { slice::from_raw_parts(utf8, len) };
    str::from_utf8(bytes)
        .map_err(|err| CoreError::invalid_argument(format!("Invalid UTF-8: {err}")))
}

unsafe fn c_text<'a>(text: *const c_char) -> Result<&'a str, CoreError> {
    if text.is_null() {
        return Err(CoreError::invalid_argument("String input is NULL"));
    }
    // SAFETY: The caller must provide a readable NUL-terminated C string whose
    // allocation/range satisfies CStr::from_ptr's requirements. Its validity
    // cannot be determined from the pointer value alone.
    unsafe { CStr::from_ptr(text) }
        .to_str()
        .map_err(|err| CoreError::invalid_argument(format!("Invalid UTF-8: {err}")))
}

unsafe fn session_mut<'a>(session: *mut TypstCoreSession) -> Result<&'a mut Session, CoreError> {
    // SAFETY: A non-null handle must be live, exclusively accessed, and returned
    // by session_new. as_mut performs the explicit NULL check.
    unsafe { session.as_mut() }
        .map(|handle| &mut handle.session)
        .ok_or_else(|| CoreError::invalid_argument("Session is NULL"))
}

unsafe fn session_ref<'a>(session: *mut TypstCoreSession) -> Result<&'a Session, CoreError> {
    // SAFETY: A non-null handle must be live and returned by session_new, and
    // must not be mutated concurrently. as_ref performs the explicit NULL check.
    unsafe { session.as_ref() }
        .map(|handle| &handle.session)
        .ok_or_else(|| CoreError::invalid_argument("Session is NULL"))
}

fn json_bytes(value: &(impl serde::Serialize + ?Sized)) -> Result<Vec<u8>, CoreError> {
    serde_json::to_vec(value)
        .map_err(|err| CoreError::invalid_state(format!("JSON serialization failed: {err}")))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_session_new(
    root_utf8: *const c_char,
    options_json: *const c_char,
    error: *mut TypstCoreBuf,
) -> *mut TypstCoreSession {
    let mut result = ptr::null_mut();
    // SAFETY: Raw arguments follow the module's caller pointer contract. The
    // boundary catches construction, parsing, and error-reporting panics.
    unsafe {
        boundary(error, || {
            let root = if root_utf8.is_null() {
                None
            } else {
                let root = c_text(root_utf8)?;
                (!root.is_empty()).then_some(root)
            };
            let options = if options_json.is_null() {
                Options::default()
            } else {
                serde_json::from_str::<Options>(c_text(options_json)?).map_err(|err| {
                    CoreError::invalid_argument(format!("Invalid options JSON: {err}"))
                })?
            };
            let session = Session::new(root, options)?;
            result = Box::into_raw(Box::new(TypstCoreSession { session }));
            Ok(())
        });
    }
    result
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_session_free(session: *mut TypstCoreSession) {
    let _ = caught(|| {
        if !session.is_null() {
            // SAFETY: A non-null handle must be an unfreed Box returned by
            // session_new. NULL is explicitly accepted.
            unsafe { drop(Box::from_raw(session)) };
        }
    });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_set_source(
    session: *mut TypstCoreSession,
    utf8: *const u8,
    len: usize,
    error: *mut TypstCoreBuf,
) -> i32 {
    // SAFETY: Arguments satisfy the module's pointer contract; helpers check
    // NULL, range length, and UTF-8 before accessing the source.
    unsafe {
        boundary(error, || {
            let text = source_text(utf8, len)?;
            session_mut(session)?.set_source(text);
            Ok(())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_compile(
    session: *mut TypstCoreSession,
    timestamp: i64,
    json: *mut TypstCoreBuf,
    error: *mut TypstCoreBuf,
) -> i32 {
    // SAFETY: Outputs are writable and disjoint; session is NULL or a valid handle.
    unsafe {
        boundary(error, || {
            clear_buf(json);
            if json.is_null() {
                return Err(CoreError::invalid_argument("JSON output is NULL"));
            }
            let result = session_mut(session)?.compile(timestamp)?;
            json.write(TypstCoreBuf::from_vec(json_bytes(&result)?));
            Ok(())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_render_page(
    session: *mut TypstCoreSession,
    page: usize,
    pixels_per_point: f64,
    image: *mut TypstCoreImage,
    error: *mut TypstCoreBuf,
) -> i32 {
    // SAFETY: Outputs are writable and disjoint; session is NULL or a valid handle.
    unsafe {
        boundary(error, || {
            if !image.is_null() {
                image.write(TypstCoreImage::default());
            }
            if image.is_null() {
                return Err(CoreError::invalid_argument("Image output is NULL"));
            }
            let CoreImage {
                width,
                height,
                data,
            } = session_ref(session)?.render_page(page, pixels_per_point)?;
            let buffer = TypstCoreBuf::from_vec(data);
            image.write(TypstCoreImage {
                width,
                height,
                data: buffer.data,
                len: buffer.len,
                cap: buffer.cap,
            });
            Ok(())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_page_svg(
    session: *mut TypstCoreSession,
    page: usize,
    svg: *mut TypstCoreBuf,
    error: *mut TypstCoreBuf,
) -> i32 {
    // SAFETY: Outputs are writable and disjoint; session is NULL or a valid handle.
    unsafe {
        boundary(error, || {
            clear_buf(svg);
            if svg.is_null() {
                return Err(CoreError::invalid_argument("SVG output is NULL"));
            }
            let text = session_ref(session)?.page_svg(page)?;
            svg.write(TypstCoreBuf::from_vec(text.into_bytes()));
            Ok(())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_export_pdf(
    session: *mut TypstCoreSession,
    path_utf8: *const c_char,
    error: *mut TypstCoreBuf,
) -> i32 {
    // SAFETY: The path, when non-null, is a valid C string; the session is NULL
    // or a live handle. The error output is writable and disjoint.
    unsafe {
        boundary(error, || {
            let path = c_text(path_utf8)?;
            session_ref(session)?.export_pdf(Path::new(path))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_metadata(
    session: *mut TypstCoreSession,
    json: *mut TypstCoreBuf,
    error: *mut TypstCoreBuf,
) -> i32 {
    // SAFETY: Outputs are writable and disjoint; session is NULL or a valid handle.
    unsafe {
        boundary(error, || {
            clear_buf(json);
            if json.is_null() {
                return Err(CoreError::invalid_argument("JSON output is NULL"));
            }
            let metadata = session_ref(session)?.metadata()?;
            json.write(TypstCoreBuf::from_vec(json_bytes(metadata)?));
            Ok(())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_highlight(
    utf8: *const u8,
    len: usize,
    json: *mut TypstCoreBuf,
    error: *mut TypstCoreBuf,
) -> i32 {
    // SAFETY: Outputs are writable and disjoint, and a non-null input points to
    // len readable bytes. Explicit validation precedes input/output access.
    unsafe {
        boundary(error, || {
            clear_buf(json);
            if json.is_null() {
                return Err(CoreError::invalid_argument("JSON output is NULL"));
            }
            let result = highlight(source_text(utf8, len)?);
            json.write(TypstCoreBuf::from_vec(json_bytes(&result)?));
            Ok(())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_typst_version(version: *mut TypstCoreBuf) -> i32 {
    // SAFETY: A non-null output is writable; there is no error output for this call.
    unsafe {
        boundary(ptr::null_mut(), || {
            clear_buf(version);
            if version.is_null() {
                return Err(CoreError::invalid_argument("Version output is NULL"));
            }
            version.write(TypstCoreBuf::from_vec(typst_version().into_bytes()));
            Ok(())
        })
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn typstcore_abi_version() -> u32 {
    caught(|| 1).unwrap_or(0)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_buf_free(buf: *mut TypstCoreBuf) {
    let _ = caught(|| {
        if !buf.is_null() {
            // SAFETY: The slot is initialized and writable. A non-null data
            // pointer and its unchanged len/cap originate from this module.
            // Reset before dropping, so another call on this slot is harmless.
            unsafe {
                let owned = ptr::replace(buf, TypstCoreBuf::default());
                if !owned.data.is_null() {
                    drop(Vec::from_raw_parts(owned.data, owned.len, owned.cap));
                }
            }
        }
    });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn typstcore_image_free(image: *mut TypstCoreImage) {
    let _ = caught(|| {
        if !image.is_null() {
            // SAFETY: The slot is initialized and writable; its unchanged
            // allocation fields were returned by render_page. Reset first for
            // repeated frees of the same slot, including its dimensions.
            unsafe {
                let owned = ptr::replace(image, TypstCoreImage::default());
                if !owned.data.is_null() {
                    drop(Vec::from_raw_parts(owned.data, owned.len, owned.cap));
                }
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    fn assert_empty(buf: &TypstCoreBuf) {
        assert!(buf.data.is_null());
        assert_eq!((buf.len, buf.cap), (0, 0));
    }

    // Sentinel pointers are only written over, never dereferenced or freed.
    fn untouched_output() -> TypstCoreBuf {
        TypstCoreBuf {
            data: ptr::dangling_mut(),
            len: 123,
            cap: 456,
        }
    }

    #[test]
    fn null_arguments_clear_outputs_and_return_invalid_argument() {
        // SAFETY: All non-null arguments below are valid, separate stack slots;
        // the functions must reject NULL handles/outputs before any use.
        unsafe {
            let mut error = untouched_output();
            let mut output = untouched_output();
            assert_eq!(
                typstcore_compile(ptr::null_mut(), 0, &mut output, &mut error),
                1
            );
            assert_empty(&output);
            assert!(error.len > 0);
            typstcore_buf_free(&mut error);

            output = untouched_output();
            assert_eq!(
                typstcore_page_svg(ptr::null_mut(), 0, &mut output, &mut error),
                1
            );
            assert_empty(&output);
            typstcore_buf_free(&mut error);

            output = untouched_output();
            assert_eq!(
                typstcore_metadata(ptr::null_mut(), &mut output, &mut error),
                1
            );
            assert_empty(&output);
            typstcore_buf_free(&mut error);

            let mut image = TypstCoreImage {
                width: 1,
                height: 2,
                data: ptr::dangling_mut(),
                len: 3,
                cap: 4,
            };
            assert_eq!(
                typstcore_render_page(ptr::null_mut(), 0, 1.0, &mut image, &mut error),
                1
            );
            assert_eq!(
                (image.width, image.height, image.len, image.cap),
                (0, 0, 0, 0)
            );
            assert!(image.data.is_null());
            typstcore_buf_free(&mut error);

            assert_eq!(
                typstcore_set_source(ptr::null_mut(), ptr::null(), 0, ptr::null_mut()),
                1
            );
            assert_eq!(
                typstcore_export_pdf(ptr::null_mut(), ptr::null(), ptr::null_mut()),
                1
            );
            assert_eq!(
                typstcore_compile(ptr::null_mut(), 0, ptr::null_mut(), ptr::null_mut()),
                1
            );
            assert_eq!(
                typstcore_render_page(ptr::null_mut(), 0, 1.0, ptr::null_mut(), ptr::null_mut()),
                1
            );
            assert_eq!(
                typstcore_page_svg(ptr::null_mut(), 0, ptr::null_mut(), ptr::null_mut()),
                1
            );
            assert_eq!(
                typstcore_metadata(ptr::null_mut(), ptr::null_mut(), ptr::null_mut()),
                1
            );
            assert_eq!(
                typstcore_highlight(ptr::null(), 0, ptr::null_mut(), ptr::null_mut()),
                1
            );
            assert_eq!(typstcore_typst_version(ptr::null_mut()), 1);
        }
    }

    #[test]
    fn highlight_validates_ranges_and_utf8_before_access() {
        // SAFETY: The invalid pointer/length combinations are rejected before
        // constructing a slice; the single invalid UTF-8 byte is readable.
        unsafe {
            let mut output = untouched_output();
            assert_eq!(
                typstcore_highlight(ptr::null(), 1, &mut output, ptr::null_mut()),
                1
            );
            assert_empty(&output);
            assert_eq!(
                typstcore_highlight(
                    ptr::dangling(),
                    isize::MAX as usize + 1,
                    &mut output,
                    ptr::null_mut()
                ),
                1
            );
            assert_empty(&output);
            assert_eq!(
                typstcore_highlight([0xff].as_ptr(), 1, &mut output, ptr::null_mut()),
                1
            );
            assert_empty(&output);
        }
    }

    #[test]
    fn constructor_rejects_invalid_options_and_c_string_utf8() {
        // SAFETY: Inputs are valid NUL-terminated byte arrays and error is a
        // writable slot. Parsing fails before Session construction is attempted.
        unsafe {
            let mut error = TypstCoreBuf::default();
            for options in [
                c"".as_ptr(),
                c"{".as_ptr(),
                c"null".as_ptr(),
                c"{\"allowPreviewPackages\":\"true\"}".as_ptr(),
                c"{\"fixedTimestamp\":\"yesterday\"}".as_ptr(),
                c"{\"fixedTimestamp\":1.5}".as_ptr(),
                c"{\"fontPaths\":[42]}".as_ptr(),
            ] {
                assert!(typstcore_session_new(ptr::null(), options, &mut error).is_null());
                assert!(error.len > 0);
                typstcore_buf_free(&mut error);
            }
            let bad_utf8 = [0xff_u8, 0];
            assert!(
                typstcore_session_new(bad_utf8.as_ptr().cast(), ptr::null(), &mut error).is_null()
            );
            assert!(error.len > 0);
            typstcore_buf_free(&mut error);
            assert!(
                typstcore_session_new(ptr::null(), bad_utf8.as_ptr().cast(), &mut error).is_null()
            );
            typstcore_buf_free(&mut error);
        }
    }

    #[test]
    fn session_lifecycle_retains_last_successful_document_through_ffi() {
        use std::ffi::CString;
        use std::time::{SystemTime, UNIX_EPOCH};

        unsafe fn take_json(buf: &mut TypstCoreBuf) -> serde_json::Value {
            assert!(!buf.data.is_null() && buf.len > 0);
            // SAFETY: This helper is called only with a live FFI result; parse
            // within its returned length and release its original allocation.
            unsafe {
                let value = serde_json::from_slice(slice::from_raw_parts(buf.data, buf.len))
                    .expect("FFI result must contain valid JSON");
                typstcore_buf_free(buf);
                value
            }
        }

        let unique = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let directory = Path::new(env!("CARGO_MANIFEST_DIR")).join("target/test-data");
        let pdf_path = directory.join(format!("ffi-session-{}-{unique}.pdf", std::process::id()));
        let c_path = CString::new(pdf_path.to_str().unwrap()).unwrap();

        // SAFETY: Every non-null pointer refers to a live source/C string or a
        // separate initialized output slot. Returned allocations are accessed
        // within their lengths and freed before reuse; the session stays on this
        // thread and is freed after its final call.
        unsafe {
            let mut error = TypstCoreBuf::default();
            let mut json = TypstCoreBuf::default();
            let mut image = TypstCoreImage::default();
            let mut svg = TypstCoreBuf::default();
            let session = typstcore_session_new(
                ptr::null(),
                c"{\"fixedTimestamp\":1700000000,\"fontPaths\":[]}".as_ptr(),
                &mut error,
            );
            assert!(!session.is_null());
            assert_empty(&error);

            // Session validation gives the missing-document error priority over
            // scale validation, even when the scale itself is invalid.
            assert_eq!(
                typstcore_render_page(session, 0, f64::NAN, &mut image, &mut error),
                2
            );
            assert!(image.data.is_null());
            assert_eq!(
                (image.width, image.height, image.len, image.cap),
                (0, 0, 0, 0)
            );
            assert!(error.len > 0);
            typstcore_buf_free(&mut error);

            let source = "#set page(width: 120pt, height: 90pt, margin: 8pt)\n= Introduction <intro>\nHello from the FFI.\n";
            assert_eq!(
                typstcore_set_source(session, source.as_ptr(), source.len(), &mut error),
                OK
            );
            assert_empty(&error);
            assert_eq!(typstcore_compile(session, 0, &mut json, &mut error), OK);
            assert_empty(&error);
            let compiled = take_json(&mut json);
            assert_eq!(compiled["success"], true, "{compiled}");
            assert!(compiled["diagnostics"].is_array());
            let pages = compiled["pages"].as_array().unwrap();
            assert_eq!(pages.len(), 1);
            let page = &pages[0];
            assert_eq!(page["pageNumber"], 1);
            assert!(page["widthPoints"].as_f64().unwrap() > 0.0);
            assert!(page["heightPoints"].as_f64().unwrap() > 0.0);
            assert!(page["fingerprint"].as_u64().is_some());

            assert_eq!(typstcore_metadata(session, &mut json, &mut error), OK);
            assert_empty(&error);
            let metadata = take_json(&mut json);
            assert!(metadata["fingerprint"].as_u64().is_some());
            let outline = metadata["outline"].as_array().unwrap();
            assert!(
                outline
                    .iter()
                    .any(|item| item["title"] == "Introduction" && item["level"] == 1)
            );
            assert!(
                metadata["labels"]
                    .as_array()
                    .unwrap()
                    .iter()
                    .any(|item| item["name"] == "intro")
            );

            assert_eq!(
                typstcore_render_page(session, 0, 1.0, &mut image, &mut error),
                OK
            );
            assert_empty(&error);
            assert!(image.width > 0 && image.height > 0);
            assert_eq!(
                image.width as f64,
                page["widthPoints"].as_f64().unwrap().ceil()
            );
            assert_eq!(
                image.height as f64,
                page["heightPoints"].as_f64().unwrap().ceil()
            );
            assert!(!image.data.is_null());
            assert_eq!(image.len, image.width as usize * image.height as usize * 4);
            assert!(image.cap >= image.len);
            let dimensions = (image.width, image.height);
            let rendered = slice::from_raw_parts(image.data, image.len).to_vec();
            assert!(rendered.chunks_exact(4).any(|pixel| pixel[3] != 0));
            typstcore_image_free(&mut image);

            assert_eq!(typstcore_page_svg(session, 0, &mut svg, &mut error), OK);
            assert_empty(&error);
            assert!(
                str::from_utf8(slice::from_raw_parts(svg.data, svg.len))
                    .unwrap()
                    .contains("<svg")
            );
            typstcore_buf_free(&mut svg);

            std::fs::create_dir_all(&directory).unwrap();
            assert_eq!(
                typstcore_export_pdf(session, c_path.as_ptr(), &mut error),
                OK
            );
            assert_empty(&error);
            let pdf = std::fs::read(&pdf_path).unwrap();
            assert!(pdf.starts_with(b"%PDF-"));

            let invalid_source = "#let broken = (\n";
            assert_eq!(
                typstcore_set_source(
                    session,
                    invalid_source.as_ptr(),
                    invalid_source.len(),
                    &mut error
                ),
                OK
            );
            assert_empty(&error);

            // Check invalidation immediately after set_source and again after a
            // failed compile. The last good render/metadata stay available both times.
            for compile_invalid_source in [false, true] {
                if compile_invalid_source {
                    assert_eq!(typstcore_compile(session, 0, &mut json, &mut error), OK);
                    assert_empty(&error);
                    let failed = take_json(&mut json);
                    assert_eq!(failed["success"], false);
                    assert!(failed["pages"].as_array().unwrap().is_empty());
                    assert!(
                        failed["diagnostics"]
                            .as_array()
                            .unwrap()
                            .iter()
                            .any(|diagnostic| diagnostic["severity"] == "error")
                    );
                }

                assert_eq!(
                    typstcore_export_pdf(session, c_path.as_ptr(), &mut error),
                    2
                );
                assert!(error.len > 0);
                typstcore_buf_free(&mut error);
                assert_eq!(std::fs::read(&pdf_path).unwrap(), pdf);

                assert_eq!(typstcore_metadata(session, &mut json, &mut error), OK);
                assert_empty(&error);
                assert_eq!(take_json(&mut json), metadata);

                assert_eq!(
                    typstcore_render_page(session, 0, 1.0, &mut image, &mut error),
                    OK
                );
                assert_empty(&error);
                assert_eq!((image.width, image.height), dimensions);
                assert_eq!(image.len, image.width as usize * image.height as usize * 4);
                assert_eq!(
                    slice::from_raw_parts(image.data, image.len),
                    rendered.as_slice()
                );
                typstcore_image_free(&mut image);
            }

            typstcore_buf_free(&mut json);
            typstcore_buf_free(&mut svg);
            typstcore_buf_free(&mut error);
            typstcore_image_free(&mut image);
            typstcore_session_free(session);
        }
    }

    #[test]
    fn highlight_returns_json_and_clears_error_on_success() {
        // SAFETY: Source slices remain live; returned buffers are read within
        // their lengths and freed using their original allocation metadata.
        unsafe {
            for source in ["", "= Heading\n#let x = \"é\""] {
                let mut output = TypstCoreBuf::default();
                let mut error = untouched_output();
                let input = if source.is_empty() {
                    ptr::null()
                } else {
                    source.as_ptr()
                };
                assert_eq!(
                    typstcore_highlight(input, source.len(), &mut output, &mut error),
                    OK
                );
                assert_empty(&error);
                let json: serde_json::Value =
                    serde_json::from_slice(slice::from_raw_parts(output.data, output.len)).unwrap();
                let spans = json["spans"].as_array().unwrap();
                for span in spans {
                    let start = span["start"].as_u64().unwrap() as usize;
                    let end = span["end"].as_u64().unwrap() as usize;
                    assert!(start <= end && end <= source.len());
                    assert!(source.is_char_boundary(start) && source.is_char_boundary(end));
                    assert!(span["kind"].is_string());
                }
                typstcore_buf_free(&mut output);
            }
        }
    }

    #[test]
    fn version_is_plain_utf8_and_frees_are_null_safe_and_idempotent() {
        // SAFETY: Stack slots are valid and allocation metadata is preserved
        // until the first free. Repeated frees operate on the zeroed slots.
        unsafe {
            let mut version = TypstCoreBuf::default();
            assert_eq!(typstcore_typst_version(&mut version), OK);
            assert_eq!(
                str::from_utf8(slice::from_raw_parts(version.data, version.len)).unwrap(),
                typst_version()
            );
            typstcore_buf_free(&mut version);
            typstcore_buf_free(&mut version);
            assert_empty(&version);

            let data = TypstCoreBuf::from_vec(vec![1, 2, 3, 4]);
            let mut image = TypstCoreImage {
                width: 1,
                height: 1,
                data: data.data,
                len: data.len,
                cap: data.cap,
            };
            typstcore_image_free(&mut image);
            typstcore_image_free(&mut image);
            assert_eq!(
                (image.width, image.height, image.len, image.cap),
                (0, 0, 0, 0)
            );
            assert!(image.data.is_null());
            typstcore_buf_free(ptr::null_mut());
            typstcore_image_free(ptr::null_mut());
            typstcore_session_free(ptr::null_mut());
        }
        assert_eq!(typstcore_abi_version(), 1);
    }

    #[test]
    fn boundary_converts_panics_to_status_and_error() {
        // SAFETY: The error output is a valid writable slot; the injected panic
        // exercises the same boundary used by status-returning exports.
        unsafe {
            let mut error = untouched_output();
            assert_eq!(boundary(&mut error, || panic!("test panic")), PANIC);
            assert!(error.len > 0);
            typstcore_buf_free(&mut error);
            assert_eq!(boundary(ptr::null_mut(), || panic!("test panic")), PANIC);
        }
    }
}
