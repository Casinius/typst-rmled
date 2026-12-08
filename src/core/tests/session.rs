// SPDX-License-Identifier: Apache-2.0
use std::path::PathBuf;
use std::sync::atomic::{AtomicUsize, Ordering};

use typst_core::{Options, Session, highlight};

static NEXT: AtomicUsize = AtomicUsize::new(0);

struct Scratch(PathBuf);

impl Scratch {
    fn new() -> Self {
        let path = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("target/test-data")
            .join(format!(
                "session-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed)
            ));
        std::fs::create_dir_all(&path).unwrap();
        Self(path)
    }
}

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn session() -> Session {
    Session::new(
        None,
        Options {
            font_paths: vec![PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../assets/fonts")],
            ..Default::default()
        },
    )
    .unwrap()
}

fn compile(session: &mut Session, text: &str) -> typst_core::CompileResult {
    session.set_source(text);
    session.compile(0).unwrap()
}

#[test]
fn document_renders_svg_rgba_pdf_and_metadata() {
    let mut session = session();
    let compiled = compile(
        &mut session,
        "#set page(width: 120pt, height: 80pt, margin: 8pt)\n#set text(font: \"DejaVu Sans\")\n= Introduction <intro>\nHello, core!",
    );
    assert!(compiled.success, "{:?}", compiled.diagnostics);
    assert!(
        !compiled
            .diagnostics
            .iter()
            .any(|diag| diag.message.contains("unknown font"))
    );
    assert_eq!(compiled.pages.len(), 1);
    let page = &compiled.pages[0];
    assert_eq!(page.page_number, 1);
    assert!((page.width_points - 120.0).abs() < 1e-6);
    assert!((page.height_points - 80.0).abs() < 1e-6);
    let svg = session.page_svg(0).unwrap();
    assert!(svg.contains("<svg"));
    let image = session.render_page(0, 1.5).unwrap();
    assert_eq!((image.width, image.height), (180, 120));
    assert_eq!(
        image.data.len(),
        image.width as usize * image.height as usize * 4
    );
    let metadata = session.metadata().unwrap();
    assert_eq!(metadata.outline.len(), 1);
    assert_eq!(metadata.outline[0].level, 1);
    assert_eq!(metadata.outline[0].title, "Introduction");
    assert_eq!(metadata.outline[0].position.as_ref().unwrap().line, 2);
    assert!(metadata.labels.iter().any(|label| label.name == "intro"));
    let scratch = Scratch::new();
    let pdf = scratch.0.join("document.pdf");
    session.export_pdf(&pdf).unwrap();
    assert!(std::fs::read(&pdf).unwrap().starts_with(b"%PDF-"));
    assert_eq!(session.export_pdf(&scratch.0).unwrap_err().status, 3);
}

#[test]
fn edits_and_failed_compile_keep_previous_document_but_block_export() {
    let scratch = Scratch::new();
    let mut session = session();
    assert_eq!(session.metadata().unwrap_err().status, 2);
    assert_eq!(session.page_svg(0).unwrap_err().status, 2);
    assert_eq!(session.render_page(0, 1.0).err().unwrap().status, 2);
    assert_eq!(
        session
            .export_pdf(&scratch.0.join("absent.pdf"))
            .unwrap_err()
            .status,
        2
    );
    assert!(compile(&mut session, "= Previous <old>\nHello").success);
    let previous_svg = session.page_svg(0).unwrap();
    let previous_metadata = serde_json::to_value(session.metadata().unwrap()).unwrap();
    session.set_source("#let x = (");
    assert_eq!(
        session
            .export_pdf(&scratch.0.join("edited.pdf"))
            .unwrap_err()
            .status,
        2
    );
    assert_eq!(session.page_svg(0).unwrap(), previous_svg);
    let result = session.compile(0).unwrap();
    assert!(!result.success);
    assert!(result.pages.is_empty());
    assert!(
        result
            .diagnostics
            .iter()
            .any(|diag| diag.severity == "error")
    );
    assert!(result.diagnostics.iter().all(|diag| diag.file.is_empty()));
    assert!(result.diagnostics.iter().any(|diag| diag.range.is_some()));
    assert_eq!(session.page_svg(0).unwrap(), previous_svg);
    assert!(!session.render_page(0, 0.25).unwrap().data.is_empty());
    assert_eq!(
        serde_json::to_value(session.metadata().unwrap()).unwrap(),
        previous_metadata
    );
    assert_eq!(
        session
            .export_pdf(&scratch.0.join("failed.pdf"))
            .unwrap_err()
            .status,
        2
    );
    assert!(!scratch.0.join("failed.pdf").exists());
    assert!(compile(&mut session, "Recovered").success);
    session
        .export_pdf(&scratch.0.join("recovered.pdf"))
        .unwrap();
}

#[test]
fn timestamp_override_changes_today_without_changing_source_and_restores_base() {
    let mut session = Session::new(
        None,
        Options {
            fixed_timestamp: Some(946684800), // 2000-01-01 UTC
            ..Default::default()
        },
    )
    .unwrap();
    session.set_source("= #datetime.today(offset: 0).display(\"[year]-[month]-[day]\")");
    let result = session.compile(0).unwrap();
    assert!(result.success, "{:?}", result.diagnostics);
    assert_eq!(session.metadata().unwrap().outline[0].title, "2000-01-01");
    assert!(session.compile(1577836800).unwrap().success);
    assert_eq!(session.metadata().unwrap().outline[0].title, "2020-01-01");
    assert!(session.compile(1609459200).unwrap().success);
    assert_eq!(session.metadata().unwrap().outline[0].title, "2021-01-01");
    assert!(session.compile(0).unwrap().success);
    assert_eq!(session.metadata().unwrap().outline[0].title, "2000-01-01");
    assert_eq!(session.compile(i64::MAX).unwrap_err().status, 1);
    assert_eq!(
        session
            .export_pdf(PathBuf::from("unused.pdf").as_path())
            .unwrap_err()
            .status,
        2
    );
    assert!(
        Session::new(
            None,
            Options {
                fixed_timestamp: Some(i64::MAX),
                ..Default::default()
            }
        )
        .is_err()
    );
}

#[test]
fn highlight_uses_official_tags_and_disjoint_utf8_leaf_ranges() {
    let source = "#let x = \"hi\"\n= *你好*\n";
    let result = highlight(source);
    assert!(
        result
            .spans
            .iter()
            .any(|span| span.kind == typst_syntax::Tag::Keyword.css_class())
    );
    assert!(
        result
            .spans
            .iter()
            .any(|span| span.kind == typst_syntax::Tag::String.css_class())
    );
    assert!(
        result
            .spans
            .iter()
            .any(|span| span.kind == "typ-strong" && &source[span.start..span.end] == "你好")
    );
    for span in &result.spans {
        assert!(span.start < span.end);
        assert!(source.is_char_boundary(span.start) && source.is_char_boundary(span.end));
        assert!(!source[span.start..span.end].trim().is_empty());
    }
    assert!(
        result
            .spans
            .windows(2)
            .all(|pair| pair[0].end <= pair[1].start)
    );
    assert!(highlight("").spans.is_empty());
    assert!(highlight(" \n\t").spans.is_empty());
}

#[test]
fn empty_root_denies_relative_include_even_when_the_file_exists() {
    let mut session = session();
    // Cargo runs integration tests from the manifest directory; this real file
    // ensures that a forbidden fallback to CWD would otherwise succeed.
    let result = compile(&mut session, "#include \"Cargo.toml\"");
    assert!(!result.success);
    assert!(
        result
            .diagnostics
            .iter()
            .any(|diag| diag.message.contains("access denied")),
        "{:?}",
        result.diagnostics
    );
}

#[test]
fn relative_project_files_reload_and_diagnostics_use_virtual_paths() {
    let scratch = Scratch::new();
    let part = scratch.0.join("part.typ");
    std::fs::write(&part, "= First").unwrap();
    let mut session = Session::new(scratch.0.to_str(), Options::default()).unwrap();
    assert!(compile(&mut session, "#include \"part.typ\"").success);
    assert_eq!(session.metadata().unwrap().outline[0].title, "First");
    assert!(session.metadata().unwrap().outline[0].position.is_none());
    std::fs::write(&part, "= Second").unwrap();
    assert!(session.compile(0).unwrap().success);
    assert_eq!(session.metadata().unwrap().outline[0].title, "Second");
    // Parser errors have no main-file call trace, so retain the included path.
    std::fs::write(&part, "#let x = (").unwrap();
    let result = session.compile(0).unwrap();
    assert!(!result.success);
    assert!(
        result
            .diagnostics
            .iter()
            .all(|diag| diag.file.is_empty() || diag.file == "part.typ")
    );
    assert!(result.diagnostics.iter().any(|diag| diag.range.is_some()));
}

#[test]
fn main_read_reads_memory_in_an_unsaved_document() {
    let mut session = session();
    let result = compile(
        &mut session,
        "#assert(read(\"main.typ\").contains(\"memory-marker\"))\nmemory-marker",
    );
    assert!(result.success, "{:?}", result.diagnostics);
    // Same virtual filename in another session must not leak the first source.
    let mut other = Session::new(None, Options::default()).unwrap();
    let result = compile(
        &mut other,
        "#assert(not read(\"main.typ\").contains(\"memory\" + \"-marker\"))\nother",
    );
    assert!(result.success, "{:?}", result.diagnostics);
}

#[test]
fn invalid_pages_and_scales_return_invalid_argument() {
    let mut session = session();
    assert!(compile(&mut session, "Hello").success);
    assert_eq!(session.page_svg(usize::MAX).unwrap_err().status, 1);
    assert_eq!(
        session.render_page(usize::MAX, 1.0).err().unwrap().status,
        1
    );
    for ratio in [
        0.0,
        -1.0,
        f64::NAN,
        f64::INFINITY,
        f64::MAX,
    ] {
        assert_eq!(session.render_page(0, ratio).err().unwrap().status, 1);
    }
    assert!(
        compile(
            &mut session,
            "#set page(width: 1000pt, height: 1pt, margin: 0pt)"
        )
        .success
    );
    assert_eq!(session.render_page(0, 536870.912).err().unwrap().status, 1);
}

#[test]
fn errors_and_warnings_are_both_reported_in_fixed_order() {
    let mut session = session();
    let result = compile(&mut session, "#let is = 0\n#panic(\"fatal\")");
    assert!(!result.success);
    assert!(result.pages.is_empty());
    assert_eq!(result.diagnostics.first().unwrap().severity, "error");
    assert!(
        result
            .diagnostics
            .iter()
            .any(|diag| diag.severity == "warning"),
        "{:?}",
        result.diagnostics
    );
    let first_warning = result
        .diagnostics
        .iter()
        .position(|diag| diag.severity == "warning")
        .unwrap();
    assert!(
        result.diagnostics[first_warning..]
            .iter()
            .all(|diag| diag.severity == "warning")
    );
}
