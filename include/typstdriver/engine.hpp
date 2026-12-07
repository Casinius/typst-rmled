// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "typstdriver/package_options.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace typstdriver {

enum class Severity { Note, Warning, Error };
enum class LogCategory { Compilation, Export };

struct SourcePosition {
    std::size_t line = 0;
    std::size_t column = 0;
};

struct SourceRange {
    SourcePosition start;
    SourcePosition end;
};

struct Diagnostic {
    Severity severity = Severity::Note;
    LogCategory category = LogCategory::Compilation;
    std::string message;
    std::string file;
    std::optional<SourceRange> range;
    std::vector<std::string> hints;
};

struct PageInfo {
    // Typst document page number (1-based); API page indices are 0-based.
    std::uint64_t pageNumber = 0;
    double widthPoints = 0;
    double heightPoints = 0;
    std::uint64_t fingerprint = 0;
};

struct CompileResult {
    // True when compilation produced a nonempty page layout.
    bool success = false;
    std::vector<PageInfo> pages;
    std::vector<Diagnostic> diagnostics;
};

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // Tightly packed RGBA8, premultiplied alpha. Owned independently of Engine.
    std::vector<std::uint8_t> pixels;
    std::size_t stride() const noexcept { return std::size_t(width) * 4; }
};

struct PreviewPosition {
    std::size_t page = 0;
    double xPoints = 0;
    double yPoints = 0;
};

struct ToolTip { std::string content; std::string detailsUrl; };
struct Completions { SourcePosition from; std::string json; };
struct DefinitionLocation { bool inStandardLibrary = false; SourcePosition position; };
struct OutlineEntry {
    std::size_t level = 0;
    std::string title;
    std::optional<SourcePosition> position;
};
struct LabelEntry { std::string name; std::optional<SourcePosition> position; };
struct Metadata {
    std::vector<OutlineEntry> outline;
    std::vector<LabelEntry> labels;
    std::uint64_t fingerprint = 0;
};

struct Options {
    PackageOptions packages;
    // Absolute filesystem paths allowed in addition to the document root.
    std::vector<std::filesystem::path> allowedPaths;
    bool accessibilityExtras = false;
};

// Synchronous API. Serialize calls on each engine; run it on your own worker
// thread if needed. Strings are UTF-8. Pages and source coordinates are zero
// based (including renderPage/pageSvg); PageInfo::pageNumber is 1-based.
// Source columns count Unicode scalar values. Edit offsets count UTF-16
// code units, matching Katvan. Compiler failures are returned in CompileResult;
// invalid requests and failed IDE queries throw std::exception-derived errors.
class Engine {
public:
    // root is the document DIRECTORY, not its filename. Empty => unsaved input
    // with no access to relative filesystem imports.
    explicit Engine(std::filesystem::path root = {}, Options options = {});
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) = delete;
    Engine& operator=(Engine&&) = delete;

    static std::string typstVersion();
    void setSource(std::string_view utf8);
    // Invalid offsets throw; offsets cannot split a UTF-16 surrogate pair.
    void applyContentEdit(std::size_t fromUtf16, std::size_t toUtf16, std::string_view utf8);
    // Empty timestamp => current UTC time; otherwise valid ISO8601 with UTC offset.
    // Invalid timestamps throw.
    // Failed compilation retains the last successful document for rendering.
    CompileResult compile(std::string_view timestamp = {});
    Image renderPage(std::size_t page, double pixelsPerPoint = 1.0) const;
    std::string pageSvg(std::size_t page) const;

    bool exportToPdf(const std::filesystem::path& path, std::string_view version = "1.7",
                     std::string_view pdfa = {}, bool tagged = false);
    bool exportToPng(const std::filesystem::path& path, std::uint32_t dpi = 144);
    bool exportToPngMulti(const std::filesystem::path& directory, std::string_view pattern,
                          std::uint32_t dpi = 144);

    std::vector<PreviewPosition> forwardSearch(std::size_t line, std::size_t column) const;
    SourcePosition inverseSearch(PreviewPosition position) const;
    ToolTip toolTip(std::size_t line, std::size_t column) const;
    Completions completions(std::size_t line, std::size_t column, bool implicit = false) const;
    DefinitionLocation definition(std::size_t line, std::size_t column) const;
    Metadata metadata() const;
    std::size_t pageWordCount(std::size_t page) const;
    static std::string symbolsJson();

    // All paths must be absolute; relative paths throw std::invalid_argument.
    void setAllowedPaths(const std::vector<std::filesystem::path>& paths);
    void setAccessibilityExtras(bool enabled);
    void discardLookupCaches();
    std::vector<Diagnostic> diagnostics() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace typstdriver
