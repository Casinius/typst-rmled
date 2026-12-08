// SPDX-License-Identifier: Apache-2.0
use std::collections::hash_map::DefaultHasher;
use std::hash::{Hash, Hasher};
use std::path::Path;

use serde::Serialize;
use typst::diag::{Severity, SourceDiagnostic};
use typst::foundations::NativeElement;
use typst::introspection::Introspector;
use typst::model::{HeadingElem, Outlinable};
use typst::{World, WorldExt};
use typst_layout::{Page, PagedDocument};
use typst_syntax::package::PackageVersion;
use typst_syntax::{DiagSpan, FileId, LinkedNode, Tag};

use crate::CoreError;
use crate::world::{CoreWorld, Options, make_time};

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PageInfo {
    pub page_number: usize,
    pub width_points: f64,
    pub height_points: f64,
    pub fingerprint: u64,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SourceRange {
    pub start_line: usize,
    pub start_column: usize,
    pub end_line: usize,
    pub end_column: usize,
}

#[derive(Debug, Serialize)]
pub struct Diagnostic {
    pub severity: &'static str,
    pub message: String,
    pub file: String,
    pub range: Option<SourceRange>,
    pub hints: Vec<String>,
}

#[derive(Debug, Serialize)]
pub struct CompileResult {
    pub success: bool,
    pub pages: Vec<PageInfo>,
    pub diagnostics: Vec<Diagnostic>,
}

#[derive(Debug, Serialize)]
pub struct Position {
    pub line: usize,
    pub column: usize,
}

#[derive(Debug, Serialize)]
pub struct OutlineEntry {
    pub level: usize,
    pub title: String,
    pub position: Option<Position>,
}

#[derive(Debug, Serialize)]
pub struct LabelEntry {
    pub name: String,
    pub position: Option<Position>,
}

#[derive(Debug, Serialize)]
pub struct Metadata {
    pub fingerprint: u64,
    pub outline: Vec<OutlineEntry>,
    pub labels: Vec<LabelEntry>,
}

pub struct CoreImage {
    pub width: u32,
    pub height: u32,
    pub data: Vec<u8>,
}

pub struct Session {
    pub(crate) world: CoreWorld,
    base_timestamp: Option<i64>,
    document: Option<PagedDocument>,
    metadata: Option<Metadata>,
    current_source_compiled: bool,
}

impl Session {
    pub fn new(root: Option<&str>, options: Options) -> Result<Self, CoreError> {
        Ok(Self {
            world: CoreWorld::new(root, &options)?,
            base_timestamp: options.fixed_timestamp,
            document: None,
            metadata: None,
            current_source_compiled: false,
        })
    }

    pub fn set_source(&mut self, text: &str) {
        self.current_source_compiled = false;
        self.world.main.replace(text);
    }

    /// Diagnostics are ordered as errors followed by warnings. A failed compile
    /// retains the previous successful rendering and immutable metadata snapshot.
    pub fn compile(&mut self, timestamp: i64) -> Result<CompileResult, CoreError> {
        self.current_source_compiled = false;
        self.world.time.reset();
        self.world.files.reset();
        self.world.time = make_time(if timestamp == 0 {
            self.base_timestamp
        } else {
            Some(timestamp)
        })?;
        let compiled = typst::compile::<PagedDocument>(&self.world);
        let mut diagnostics = Vec::new();
        let mut pages = Vec::new();
        let success = match compiled.output {
            Ok(document) => {
                pages = document
                    .pages()
                    .iter()
                    .enumerate()
                    .map(|(index, page)| PageInfo {
                        page_number: index + 1,
                        width_points: page.frame.width().to_pt(),
                        height_points: page.frame.height().to_pt(),
                        fingerprint: page_fingerprint(page),
                    })
                    .collect();
                self.metadata = Some(snapshot(&self.world, &document, &pages));
                self.document = Some(document);
                self.current_source_compiled = true;
                typst::comemo::evict(3);
                true
            }
            Err(errors) => {
                diagnostics.extend(errors.iter().map(|diag| diagnostic(&self.world, diag)));
                false
            }
        };
        diagnostics.extend(
            compiled
                .warnings
                .iter()
                .map(|diag| diagnostic(&self.world, diag)),
        );
        Ok(CompileResult {
            success,
            pages,
            diagnostics,
        })
    }

    fn page(&self, page: usize) -> Result<&Page, CoreError> {
        self.document
            .as_ref()
            .ok_or_else(|| CoreError::invalid_state("no successfully compiled document"))?
            .pages()
            .get(page)
            .ok_or_else(|| CoreError::invalid_argument("page index is out of bounds"))
    }

    pub fn render_page(&self, page: usize, pixels_per_point: f64) -> Result<CoreImage, CoreError> {
        let page = self.page(page)?;
        let scale = pixels_per_point;
        if !scale.is_finite() || scale <= 0.0 {
            return Err(CoreError::invalid_argument(
                "pixels_per_point must be finite and positive",
            ));
        }
        // Reject dimensions that the pixmap and row stride cannot represent
        // rather than letting numeric overflow become a caught panic.
        let width = (scale * page.frame.width().to_pt()).round().max(1.0);
        let height = (scale * page.frame.height().to_pt()).round().max(1.0);
        if !width.is_finite()
            || !height.is_finite()
            || width > i32::MAX as f64
            || height > i32::MAX as f64
        {
            return Err(CoreError::invalid_argument(
                "render dimensions are too large",
            ));
        }
        let pixel_width = width as u32;
        let pixel_height = height as u32;
        let row_bytes = (pixel_width as usize).checked_mul(4);
        let byte_len = row_bytes.and_then(|row| row.checked_mul(pixel_height as usize));
        // Keep a deliberate ceiling: typst-render allocates the full pixmap, and
        // a failed allocation currently unwraps inside the renderer.
        const MAX_RENDER_BYTES: usize = 1 << 30;
        if byte_len.is_none_or(|bytes| bytes > MAX_RENDER_BYTES) {
            return Err(CoreError::invalid_argument(
                "render dimensions are too large",
            ));
        }
        let image = typst_render::render(
            page,
            &typst_render::RenderOptions {
                pixel_per_pt: pixels_per_point.into(),
                ..Default::default()
            },
        );
        Ok(CoreImage {
            width: image.width(),
            height: image.height(),
            data: image.take(),
        })
    }

    pub fn page_svg(&self, page: usize) -> Result<String, CoreError> {
        Ok(typst_svg::svg(
            self.page(page)?,
            &typst_svg::SvgOptions::default(),
        ))
    }

    pub fn export_pdf(&self, path: &Path) -> Result<(), CoreError> {
        if !self.current_source_compiled {
            return Err(CoreError::invalid_state(
                "current source has not compiled successfully",
            ));
        }
        let document = self
            .document
            .as_ref()
            .ok_or_else(|| CoreError::invalid_state("no successfully compiled document"))?;
        let bytes =
            typst_pdf::pdf(document, &typst_pdf::PdfOptions::default()).map_err(|errors| {
                CoreError::io(
                    errors
                        .iter()
                        .map(|error| error.message.as_str())
                        .collect::<Vec<_>>()
                        .join("; "),
                )
            })?;
        std::fs::write(path, bytes).map_err(|err| CoreError::io(err.to_string()))
    }

    pub fn metadata(&self) -> Result<&Metadata, CoreError> {
        self.metadata
            .as_ref()
            .ok_or_else(|| CoreError::invalid_state("no metadata snapshot"))
    }
}

fn page_fingerprint(page: &Page) -> u64 {
    let mut hash = DefaultHasher::new();
    page.frame.hash(&mut hash);
    page.fill.hash(&mut hash);
    hash.finish()
}

fn source_range(world: &CoreWorld, span: DiagSpan) -> Option<(FileId, SourceRange)> {
    let id = span.id()?;
    let source = world.source(id).ok()?;
    let range = world.range(span)?;
    let (start_line, start_column) = source.lines().byte_to_line_column(range.start)?;
    let (end_line, end_column) = source.lines().byte_to_line_column(range.end)?;
    Some((
        id,
        SourceRange {
            start_line,
            start_column,
            end_line,
            end_column,
        },
    ))
}

fn position(world: &CoreWorld, span: impl Into<DiagSpan>) -> Option<Position> {
    let (id, range) = source_range(world, span.into())?;
    // The fixed metadata Position schema has no file field. Do not present a
    // foreign file's coordinates as a location in the open in-memory source.
    if id != world.main_id {
        return None;
    }
    Some(Position {
        line: range.start_line,
        column: range.start_column,
    })
}

fn diagnostic(world: &CoreWorld, diag: &SourceDiagnostic) -> Diagnostic {
    let spans: Vec<DiagSpan> = std::iter::once(diag.span)
        .chain(diag.trace.iter().map(|trace| trace.span.into()))
        .collect();
    let found = spans
        .iter()
        .copied()
        .filter(|span| span.id() == Some(world.main_id))
        .chain(
            spans
                .iter()
                .copied()
                .filter(|span| span.id() != Some(world.main_id)),
        )
        .find_map(|span| source_range(world, span));
    let (id, range) = match found {
        Some((id, range)) => (Some(id), Some(range)),
        None => (diag.span.id(), None),
    };
    let file = id
        .filter(|id| id.get() != world.main_id.get())
        .map(|id| id.vpath().get_without_slash().to_owned())
        .unwrap_or_default();
    Diagnostic {
        severity: match diag.severity {
            Severity::Error => "error",
            Severity::Warning => "warning",
        },
        message: diag.message.to_string(),
        file,
        range,
        hints: diag.hints.iter().map(|hint| hint.v.to_string()).collect(),
    }
}

fn snapshot(world: &CoreWorld, document: &PagedDocument, pages: &[PageInfo]) -> Metadata {
    let introspector = document.introspector();
    let outline = introspector
        .query(&HeadingElem::ELEM.select())
        .iter()
        .filter_map(|element| {
            let heading = element.to_packed::<HeadingElem>()?;
            heading.outlined().then(|| OutlineEntry {
                level: heading.level().get(),
                title: heading.body().plain_text().to_string(),
                position: position(world, element.span()),
            })
        })
        .collect();
    let labels = introspector
        .query_labelled()
        .iter()
        .filter_map(|element| {
            Some(LabelEntry {
                name: element.label()?.resolve().to_string(),
                position: position(world, element.span()),
            })
        })
        .collect();
    let mut hash = DefaultHasher::new();
    for page in pages {
        page.fingerprint.hash(&mut hash);
    }
    Metadata {
        fingerprint: hash.finish(),
        outline,
        labels,
    }
}

#[derive(Debug, Serialize)]
pub struct HighlightSpan {
    pub start: usize,
    pub end: usize,
    pub kind: &'static str,
}

#[derive(Debug, Serialize)]
pub struct HighlightResult {
    pub spans: Vec<HighlightSpan>,
}

pub fn highlight(source: &str) -> HighlightResult {
    fn visit(
        node: &LinkedNode<'_>,
        inherited: Option<Tag>,
        source: &str,
        spans: &mut Vec<HighlightSpan>,
    ) {
        let tag = typst_syntax::highlight(node).or(inherited);
        if node.children().len() == 0 {
            let range = node.range();
            if let Some(tag) = tag
                && !source[range.clone()].trim().is_empty()
            {
                spans.push(HighlightSpan {
                    start: range.start,
                    end: range.end,
                    kind: tag.css_class(),
                });
            }
        } else {
            for child in node.children() {
                visit(&child, tag, source, spans);
            }
        }
    }
    let root = typst_syntax::parse(source);
    let mut spans = Vec::new();
    visit(&LinkedNode::new(&root), None, source, &mut spans);
    HighlightResult { spans }
}

pub fn typst_version() -> String {
    PackageVersion::compiler().to_string()
}
