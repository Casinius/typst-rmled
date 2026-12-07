// SPDX-License-Identifier: GPL-3.0-or-later
#include "typstdriver/engine.hpp"
#include "typstdriver_logger_p.h"
#include "typstdriver_packagemanager_p.h"
#include "typstdriver_rs/src/bridge.rs.h"

#include <cmath>
#include <ctime>
#include <stdexcept>
#include <utility>

namespace typstdriver {
namespace {

namespace ffi = ::katvan::typstdriver;

template<class Function>
decltype(auto) rustCall(Function&& function)
{
    try {
        return std::forward<Function>(function)();
    } catch (const rust::Error& error) {
        throw std::runtime_error(error.what());
    }
}

rust::Str asRust(std::string_view text)
{
    return rust::Str(text.empty() ? "" : text.data(), text.size());
}

std::string asString(const rust::String& text)
{
    return std::string(text.data(), text.size());
}

std::string pathUtf8(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

std::string currentTimestamp()
{
    const auto now = std::time(nullptr);
    std::tm utc {};
#ifdef _WIN32
    if (gmtime_s(&utc, &now) != 0) {
#else
    if (gmtime_r(&now, &utc) == nullptr) {
#endif
        throw std::runtime_error("Cannot obtain current UTC time");
    }
    char text[32];
    if (std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S+00:00", &utc) == 0) {
        throw std::runtime_error("Cannot format current UTC time");
    }
    return text;
}

SourcePosition position(const ffi::SourcePosition& value)
{
    return {value.line, value.column};
}

void validateDpi(std::uint32_t dpi)
{
    if (dpi == 0) {
        throw std::invalid_argument("DPI must be greater than zero");
    }
}

} // namespace

struct Engine::Impl {
    // Both diagnostic vectors outlive the proxies and the Rust engine.
    std::vector<Diagnostic> sink;
    std::vector<Diagnostic> compilationDiagnostics;
    std::size_t pageCount = 0;
    ffi::LoggerProxy logger;
    ffi::PackageManagerProxy packages;
    std::optional<rust::Box<ffi::EngineImpl>> engine;

    explicit Impl(PackageOptions options) : logger(&sink), packages(std::move(options)) {}
};

Engine::Engine(std::filesystem::path root, Options options)
{
    rustCall([&] {
        if (!root.empty() && std::filesystem::exists(root)) {
            root = std::filesystem::weakly_canonical(root);
        }
        const auto rootText = pathUtf8(root);
        impl_ = std::make_unique<Impl>(std::move(options.packages));
        impl_->engine.emplace(ffi::create_engine_impl(impl_->logger, impl_->packages, asRust(rootText)));
        setAllowedPaths(options.allowedPaths);
        setAccessibilityExtras(options.accessibilityExtras);
    });
}

Engine::~Engine() = default;

std::string Engine::typstVersion()
{
    return rustCall([] { return asString(ffi::typst_version()); });
}

void Engine::setSource(std::string_view utf8)
{
    rustCall([&] { impl_->engine.value()->set_source(asRust(utf8)); });
}

void Engine::applyContentEdit(std::size_t fromUtf16, std::size_t toUtf16, std::string_view utf8)
{
    if (fromUtf16 > toUtf16) {
        throw std::invalid_argument("Edit start must not exceed edit end");
    }
    rustCall([&] { impl_->engine.value()->apply_content_edit(fromUtf16, toUtf16, asRust(utf8)); });
}

CompileResult Engine::compile(std::string_view timestamp)
{
    return rustCall([&] {
        const auto now = timestamp.empty() ? currentTimestamp() : std::string(timestamp);
        impl_->sink.clear();
        const auto pages = impl_->engine.value()->compile(asRust(now));
        CompileResult result;
        result.success = !pages.empty();
        result.pages.reserve(pages.size());
        for (const auto& page : pages) {
            result.pages.push_back({page.page_num, page.width_pts, page.height_pts, page.fingerprint});
        }
        if (result.success) {
            impl_->pageCount = pages.size();
        }
        impl_->compilationDiagnostics = impl_->sink;
        result.diagnostics = impl_->compilationDiagnostics;
        return result;
    });
}

Image Engine::renderPage(std::size_t page, double pixelsPerPoint) const
{
    if (!std::isfinite(pixelsPerPoint) || pixelsPerPoint <= 0) {
        throw std::invalid_argument("Pixels per point must be positive and finite");
    }
    return rustCall([&] {
        const auto rendered = impl_->engine.value()->render_page(page, pixelsPerPoint);
        return Image {rendered.width_px, rendered.height_px,
                      std::vector<std::uint8_t>(rendered.buffer.begin(), rendered.buffer.end())};
    });
}

std::string Engine::pageSvg(std::size_t page) const
{
    return rustCall([&] { return asString(impl_->engine.value()->page_svg(page)); });
}

bool Engine::exportToPdf(const std::filesystem::path& path, std::string_view version,
                         std::string_view pdfa, bool tagged)
{
    return rustCall([&] {
        const auto text = pathUtf8(path);
        return impl_->engine.value()->export_pdf(asRust(text), asRust(version), asRust(pdfa), tagged);
    });
}

bool Engine::exportToPng(const std::filesystem::path& path, std::uint32_t dpi)
{
    validateDpi(dpi);
    return rustCall([&] {
        const auto text = pathUtf8(path);
        return impl_->engine.value()->export_png(asRust(text), dpi);
    });
}

bool Engine::exportToPngMulti(const std::filesystem::path& directory, std::string_view pattern,
                              std::uint32_t dpi)
{
    validateDpi(dpi);
    return rustCall([&] {
        const auto text = pathUtf8(directory);
        return impl_->engine.value()->export_png_multi(asRust(text), asRust(pattern), dpi);
    });
}

std::vector<PreviewPosition> Engine::forwardSearch(std::size_t line, std::size_t column) const
{
    return rustCall([&] {
        const auto positions = impl_->engine.value()->forward_search(line, column);
        std::vector<PreviewPosition> result;
        result.reserve(positions.size());
        for (const auto& pos : positions) {
            result.push_back({pos.page, pos.x_pts, pos.y_pts});
        }
        return result;
    });
}

SourcePosition Engine::inverseSearch(PreviewPosition pos) const
{
    if (pos.page >= impl_->pageCount || !std::isfinite(pos.xPoints) || !std::isfinite(pos.yPoints)) {
        throw std::invalid_argument("Invalid preview position");
    }
    return rustCall([&] {
        const ffi::PreviewPosition value {pos.page, pos.xPoints, pos.yPoints};
        return position(impl_->engine.value()->inverse_search(value));
    });
}

ToolTip Engine::toolTip(std::size_t line, std::size_t column) const
{
    return rustCall([&] {
        const auto value = impl_->engine.value()->get_tooltip(line, column);
        return ToolTip {asString(value.content), asString(value.details_url)};
    });
}

Completions Engine::completions(std::size_t line, std::size_t column, bool implicit) const
{
    return rustCall([&] {
        const auto value = impl_->engine.value()->get_completions(line, column, implicit);
        return Completions {position(value.from), asString(value.completions_json)};
    });
}

DefinitionLocation Engine::definition(std::size_t line, std::size_t column) const
{
    return rustCall([&] {
        const auto value = impl_->engine.value()->get_definition(line, column);
        return DefinitionLocation {value.in_std, position(value.position)};
    });
}

Metadata Engine::metadata() const
{
    return rustCall([&] {
        const auto value = impl_->engine.value()->get_metadata();
        Metadata result;
        result.fingerprint = value.fingerprint;
        result.outline.reserve(value.outline.size());
        for (const auto& entry : value.outline) {
            result.outline.push_back({entry.level, asString(entry.title),
                entry.has_position ? std::optional(position(entry.position)) : std::nullopt});
        }
        result.labels.reserve(value.labels.size());
        for (const auto& entry : value.labels) {
            result.labels.push_back({asString(entry.name),
                entry.has_position ? std::optional(position(entry.position)) : std::nullopt});
        }
        return result;
    });
}

std::size_t Engine::pageWordCount(std::size_t page) const
{
    return rustCall([&] { return impl_->engine.value()->count_page_words(page); });
}

std::string Engine::symbolsJson()
{
    return rustCall([] { return asString(ffi::get_all_symbols_json()); });
}

void Engine::setAllowedPaths(const std::vector<std::filesystem::path>& paths)
{
    rustCall([&] {
        rust::Vec<rust::String> values;
        values.reserve(paths.size());
        for (const auto& path : paths) {
            if (!path.is_absolute()) {
                throw std::invalid_argument("Allowed paths must be absolute: " + pathUtf8(path));
            }
            const auto text = pathUtf8(path);
            values.push_back(rust::String(text.data(), text.size()));
        }
        impl_->engine.value()->set_allowed_paths(std::move(values));
    });
}

void Engine::setAccessibilityExtras(bool enabled)
{
    rustCall([&] { impl_->engine.value()->set_compiler_flags(enabled); });
}

void Engine::discardLookupCaches()
{
    rustCall([&] { impl_->engine.value()->discard_lookup_caches(); });
}

std::vector<Diagnostic> Engine::diagnostics() const
{
    return impl_->compilationDiagnostics;
}

} // namespace typstdriver
