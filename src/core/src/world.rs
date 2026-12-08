// SPDX-License-Identifier: Apache-2.0
use std::any::Any;
use std::collections::HashSet;
use std::io::{self, Read};
use std::path::PathBuf;

use serde::Deserialize;
use typst::diag::{FileError, FileResult, PackageError};
use typst::foundations::{Bytes, Datetime, Duration};
use typst::text::{Font, FontBook};
use typst::utils::LazyHash;
use typst::{Library, LibraryExt, World};
use typst_ide::IdeWorld;
use typst_kit::datetime::Time;
use typst_kit::downloader::Downloader;
use typst_kit::files::{FileLoader, FileStore, FsRoot, SystemFiles};
use typst_kit::fonts::{self, FontStore};
use typst_kit::packages::SystemPackages;
use typst_syntax::{FileId, RootedPath, Source, VirtualPath, VirtualRoot};

use crate::CoreError;

#[derive(Debug, Default, Clone, Deserialize)]
#[serde(default, rename_all = "camelCase")]
pub struct Options {
    pub allow_preview_packages: bool,
    pub font_paths: Vec<PathBuf>,
    pub fixed_timestamp: Option<i64>,
}

/// Pass 1 deliberately has no network transport (including registry queries).
pub(crate) struct NoDownloader;

impl Downloader for NoDownloader {
    fn stream(&self, _: &dyn Any, _: &str) -> io::Result<(Option<usize>, Box<dyn Read>)> {
        Err(io::Error::new(
            io::ErrorKind::NotFound,
            "package downloads are disabled",
        ))
    }
}

pub(crate) struct CoreFiles {
    pub(crate) inner: SystemFiles,
    pub(crate) allow_preview: bool,
}

fn check_preview(id: FileId, allow: bool) -> FileResult<()> {
    if let VirtualRoot::Package(spec) = id.root()
        && spec.namespace == "preview"
        && !allow
    {
        return Err(FileError::Package(PackageError::NotFound(spec.clone())));
    }
    Ok(())
}

impl FileLoader for CoreFiles {
    fn load(&self, id: FileId) -> FileResult<Bytes> {
        // Check before SystemFiles can consult either package data or cache.
        check_preview(id, self.allow_preview)?;
        self.inner.load(id)
    }
}

pub(crate) struct CoreWorld {
    pub(crate) main: Source,
    pub(crate) main_id: FileId,
    pub(crate) files: FileStore<CoreFiles>,
    library: LazyHash<Library>,
    fonts: FontStore,
    pub(crate) time: Time,
    pub(crate) root_is_empty: bool,
    pub(crate) allow_preview: bool,
}

impl CoreWorld {
    pub(crate) fn new(root: Option<&str>, options: &Options) -> Result<Self, CoreError> {
        let root = root.filter(|root| !root.is_empty());
        let root_is_empty = root.is_none();
        let project = match root {
            Some(path) => std::fs::canonicalize(path)
                .map_err(|err| CoreError::io(format!("invalid project root: {err}")))?,
            // Never used for project files: check_access denies every non-main ID.
            None => PathBuf::from(std::path::MAIN_SEPARATOR_STR),
        };
        if !root_is_empty && !project.is_dir() {
            return Err(CoreError::invalid_argument(
                "project root must be a directory",
            ));
        }
        let path = VirtualPath::new("main.typ")
            .map_err(|err| CoreError::invalid_argument(err.to_string()))?;
        // This unique identity is created once, and preserved by Source::replace.
        let main_id = FileId::unique(RootedPath::new(VirtualRoot::Project, path));
        let files = FileStore::new(CoreFiles {
            inner: SystemFiles::new(FsRoot::new(project), SystemPackages::new(NoDownloader)),
            allow_preview: options.allow_preview_packages,
        });
        let mut fonts = FontStore::new();
        let mut seen = HashSet::new();
        for path in &options.font_paths {
            for (source, info) in fonts::scan(path) {
                let key = (
                    std::fs::canonicalize(&source.path).unwrap_or_else(|_| source.path.clone()),
                    source.index,
                );
                if seen.insert(key) {
                    fonts.push((source, info));
                }
            }
        }
        for (source, info) in fonts::system() {
            let key = (
                std::fs::canonicalize(&source.path).unwrap_or_else(|_| source.path.clone()),
                source.index,
            );
            if seen.insert(key) {
                fonts.push((source, info));
            }
        }
        fonts.extend(fonts::embedded());
        Ok(Self {
            main: Source::new(main_id, String::new()),
            main_id,
            files,
            library: LazyHash::new(Library::default()),
            fonts,
            time: make_time(options.fixed_timestamp)?,
            root_is_empty,
            allow_preview: options.allow_preview_packages,
        })
    }

    fn check_access(&self, id: FileId) -> FileResult<()> {
        if self.root_is_empty && matches!(id.root(), VirtualRoot::Project) {
            return Err(FileError::AccessDenied);
        }
        // FileStore can return an already loaded file without invoking CoreFiles.
        check_preview(id, self.allow_preview)
    }

    fn is_main(&self, id: FileId) -> bool {
        // unique() is not reachable by path. Reading "main.typ" produces a
        // separately interned ID; reserve that path for this world's memory
        // source too, without changing the stable identity used by compilation.
        id == self.main_id
            || (id.get() == self.main_id.get() && id == self.main_id.get().clone().intern())
    }
}

pub(crate) fn make_time(timestamp: Option<i64>) -> Result<Time, CoreError> {
    match timestamp {
        Some(timestamp) => Time::fixed_timestamp(timestamp)
            .map_err(|err| CoreError::invalid_argument(err.to_string())),
        None => Ok(Time::system()),
    }
}

impl World for CoreWorld {
    fn library(&self) -> &LazyHash<Library> {
        &self.library
    }
    fn book(&self) -> &LazyHash<FontBook> {
        self.fonts.book()
    }
    fn main(&self) -> FileId {
        self.main_id
    }

    fn source(&self, id: FileId) -> FileResult<Source> {
        if self.is_main(id) {
            return Ok(self.main.clone());
        }
        self.check_access(id)?;
        self.files.source(id)
    }

    fn file(&self, id: FileId) -> FileResult<Bytes> {
        if self.is_main(id) {
            return Ok(Bytes::new(self.main.text().as_bytes().to_vec()));
        }
        self.check_access(id)?;
        self.files.file(id)
    }

    fn font(&self, index: usize) -> Option<Font> {
        self.fonts.font(index)
    }
    fn today(&self, offset: Option<Duration>) -> Option<Datetime> {
        self.time.today(offset)
    }
}

impl IdeWorld for CoreWorld {
    fn upcast(&self) -> &dyn World {
        self
    }
    // The official default packages() implementation is the empty slice.
}

#[cfg(test)]
mod tests {
    use super::*;
    use typst_kit::packages::{FsPackages, UniversePackages};
    use typst_syntax::package::PackageSpec;

    #[test]
    fn cached_preview_is_denied_before_both_filesystem_and_filestore_cache() {
        let path = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("target/test-data")
            .join(format!("package-cache-{}", std::process::id()));
        let package = path.join("preview/core-policy-test/0.1.0");
        std::fs::create_dir_all(&package).unwrap();
        std::fs::write(package.join("lib.typ"), "cached content").unwrap();
        let spec: PackageSpec = "@preview/core-policy-test:0.1.0".parse().unwrap();
        let id = RootedPath::new(
            VirtualRoot::Package(spec.clone()),
            VirtualPath::new("lib.typ").unwrap(),
        )
        .intern();
        let mut world = CoreWorld::new(
            None,
            &Options {
                allow_preview_packages: true,
                ..Default::default()
            },
        )
        .unwrap();
        world.files = FileStore::new(CoreFiles {
            inner: SystemFiles::new(
                FsRoot::new(path.clone()),
                SystemPackages::from_parts(
                    None,
                    Some(FsPackages::new(&path)),
                    UniversePackages::new(NoDownloader),
                ),
            ),
            allow_preview: true,
        });
        assert_eq!(world.file(id).unwrap().as_slice(), b"cached content");
        assert_eq!(world.source(id).unwrap().text(), "cached content");
        world.allow_preview = false;
        let denied = FileError::Package(PackageError::NotFound(spec));
        assert_eq!(world.file(id).unwrap_err(), denied);
        assert_eq!(world.source(id).unwrap_err(), denied);
        world.files.loader_mut().allow_preview = false;
        assert_eq!(world.files.loader().load(id).unwrap_err(), denied);
        std::fs::remove_dir_all(&path).unwrap();
    }

    #[test]
    fn main_identity_is_stable_and_both_world_accessors_read_memory() {
        let mut world = CoreWorld::new(None, &Options::default()).unwrap();
        let id = world.main_id;
        world.main.replace("first");
        world.main.replace("second");
        assert_eq!(world.main_id, id);
        assert_eq!(world.main.id(), id);
        assert_eq!(world.source(id).unwrap().text(), "second");
        assert_eq!(world.file(id).unwrap().as_slice(), b"second");
        let alias =
            RootedPath::new(VirtualRoot::Project, VirtualPath::new("main.typ").unwrap()).intern();
        assert_ne!(alias, id);
        assert_eq!(world.file(alias).unwrap().as_slice(), b"second");
        let other = CoreWorld::new(None, &Options::default()).unwrap();
        assert_ne!(other.main_id, id);
        assert_eq!(other.file(alias).unwrap().as_slice(), b"");
        assert_eq!(other.file(id).unwrap_err(), FileError::AccessDenied);
    }

    #[test]
    fn downloader_never_opens_a_network_stream() {
        assert_eq!(
            NoDownloader
                .stream(&(), "https://packages.typst.org/preview/index.json")
                .err()
                .unwrap()
                .kind(),
            io::ErrorKind::NotFound
        );
    }
}
