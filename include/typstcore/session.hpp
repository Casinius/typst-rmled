/*
 * Typst Studio core C++ facade.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef TYPSTCORE_SESSION_HPP
#define TYPSTCORE_SESSION_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace typstcore {

enum class Severity { Warning, Error };

struct SourcePosition {
    std::size_t line = 0;
    std::size_t column = 0;
};

struct SourceRange {
    SourcePosition start;
    SourcePosition end;
};

struct Diagnostic {
    Severity severity = Severity::Error;
    std::string message;
    std::string file;
    std::optional<SourceRange> range;
    std::vector<std::string> hints;
};

struct PageInfo {
    std::uint64_t pageNumber = 0; // 1-based document page number
    double widthPoints = 0;
    double heightPoints = 0;
    std::uint64_t fingerprint = 0;
};

struct CompileResult {
    bool success = false;
    std::vector<PageInfo> pages;
    std::vector<Diagnostic> diagnostics;
};

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels; // tightly packed RGBA8, premultiplied
    std::size_t stride() const noexcept { return static_cast<std::size_t>(width) * 4; }
};

struct OutlineEntry {
    std::size_t level = 0;
    std::string title;
    std::optional<SourcePosition> position;
};

struct LabelEntry {
    std::string name;
    std::optional<SourcePosition> position;
};

struct Metadata {
    std::uint64_t fingerprint = 0;
    std::vector<OutlineEntry> outline;
    std::vector<LabelEntry> labels;
};

struct HighlightSpan {
    std::size_t start = 0; // UTF-8 byte offset
    std::size_t end = 0;   // UTF-8 byte offset, exclusive
    std::string kind;
};

struct Options {
    // Pass 1 only resolves already-cached preview packages; network download is
    // added after the core/ABI smoke passes.
    bool allowPreviewPackages = false;
    std::vector<std::filesystem::path> fontPaths;
    std::optional<std::int64_t> fixedTimestamp;
};

// Not thread-safe. Serialize calls per session; run it on a dedicated worker.
class Session {
public:
    // root is the project DIRECTORY. Unsaved input is represented by an empty
    // root; relative imports are then unavailable.
    explicit Session(std::filesystem::path root, Options options = {});
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    void setSource(std::string_view utf8);
    CompileResult compile();
    Image renderPage(std::size_t page, double pixelsPerPoint = 1.0) const;
    std::string pageSvg(std::size_t page) const;
    // Fails if the current source has not compiled successfully.
    bool exportPdf(const std::filesystem::path& path);
    // Reason for the last false return from exportPdf (empty after success).
    std::string lastError() const;
    Metadata metadata() const;
    std::vector<Diagnostic> diagnostics() const;

    static std::string typstVersion();
    static std::uint32_t abiVersion();
    static std::vector<HighlightSpan> highlight(std::string_view utf8);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace typstcore

#endif // TYPSTCORE_SESSION_HPP