/* SPDX-License-Identifier: Apache-2.0 */
#include "typstcore/session.hpp"
#include "typstcore/typstcore.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <utility>

namespace typstcore {
namespace {

using Json = nlohmann::json;

struct Buffer {
    TypstCoreBuf value{};

    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { typstcore_buf_free(&value); }

    std::string string() const
    {
        if (value.len == 0) {
            return {};
        }
        if (!value.data) {
            throw std::runtime_error("Typst core returned a null buffer with nonzero length");
        }
        return {reinterpret_cast<const char*>(value.data), value.len};
    }
};

struct CoreImage {
    TypstCoreImage value{};

    CoreImage() = default;
    CoreImage(const CoreImage&) = delete;
    CoreImage& operator=(const CoreImage&) = delete;
    ~CoreImage() { typstcore_image_free(&value); }
};

std::string pathUtf8(const std::filesystem::path& path)
{
    const auto utf8 = path.u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

void checkStatus(std::int32_t status, const Buffer& error)
{
    if (status != TYPSTCORE_OK) {
        auto message = error.string();
        if (message.empty()) {
            message = "Typst core failed with status " + std::to_string(status);
        }
        throw std::runtime_error(message);
    }
}

std::optional<SourcePosition> position(const Json& entry)
{
    const auto found = entry.find("position");
    if (found == entry.end() || found->is_null()) {
        return std::nullopt;
    }
    return SourcePosition{found->at("line").get<std::size_t>(),
                          found->at("column").get<std::size_t>()};
}

Diagnostic diagnostic(const Json& value)
{
    Diagnostic result;
    const auto severity = value.at("severity").get<std::string>();
    if (severity == "warning") {
        result.severity = Severity::Warning;
    } else if (severity == "error") {
        result.severity = Severity::Error;
    } else {
        throw std::runtime_error("Unknown Typst diagnostic severity: " + severity);
    }
    result.message = value.at("message").get<std::string>();
    result.file = value.value("file", std::string{});
    if (const auto range = value.find("range"); range != value.end() && !range->is_null()) {
        result.range = SourceRange{
            {range->at("startLine").get<std::size_t>(), range->at("startColumn").get<std::size_t>()},
            {range->at("endLine").get<std::size_t>(), range->at("endColumn").get<std::size_t>()}};
    }
    result.hints = value.value("hints", std::vector<std::string>{});
    return result;
}

} // namespace

struct Session::Impl {
    TypstCoreSession* session = nullptr;
    std::int64_t timestamp = 0;
    std::vector<Diagnostic> diagnostics;
    std::string lastError;

    ~Impl()
    {
        if (session) {
            typstcore_session_free(session);
        }
    }
};

Session::Session(std::filesystem::path root, Options options)
    : impl_(std::make_unique<Impl>())
{
    Json config = {{"allowPreviewPackages", options.allowPreviewPackages}};
    if (!options.fontPaths.empty()) {
        auto& fonts = config["fontPaths"] = Json::array();
        for (const auto& font : options.fontPaths) {
            fonts.push_back(pathUtf8(font));
        }
    }
    if (options.fixedTimestamp) {
        config["fixedTimestamp"] = *options.fixedTimestamp;
        impl_->timestamp = *options.fixedTimestamp;
    }
    const auto rootUtf8 = pathUtf8(root);
    const auto optionsJson = config.dump();
    Buffer error;
    impl_->session = typstcore_session_new(rootUtf8.c_str(), optionsJson.c_str(), &error.value);
    if (!impl_->session) {
        checkStatus(TYPSTCORE_INVALID_STATE, error);
    }
}

Session::~Session() = default;

void Session::setSource(std::string_view utf8)
{
    Buffer error;
    checkStatus(typstcore_set_source(impl_->session,
                                    reinterpret_cast<const std::uint8_t*>(utf8.data()),
                                    utf8.size(), &error.value), error);
}

CompileResult Session::compile()
{
    Buffer json;
    Buffer error;
    checkStatus(typstcore_compile(impl_->session, impl_->timestamp, &json.value, &error.value), error);
    const auto value = Json::parse(json.string());
    CompileResult result;
    result.success = value.at("success").get<bool>();
    for (const auto& page : value.at("pages")) {
        result.pages.push_back({page.at("pageNumber").get<std::uint64_t>(),
                                page.at("widthPoints").get<double>(),
                                page.at("heightPoints").get<double>(),
                                page.at("fingerprint").get<std::uint64_t>()});
    }
    for (const auto& item : value.at("diagnostics")) {
        result.diagnostics.push_back(diagnostic(item));
    }
    impl_->diagnostics = result.diagnostics;
    return result;
}

Image Session::renderPage(std::size_t page, double pixelsPerPoint) const
{
    CoreImage image;
    Buffer error;
    checkStatus(typstcore_render_page(impl_->session, page, pixelsPerPoint,
                                     &image.value, &error.value), error);
    Image result;
    result.width = image.value.width;
    result.height = image.value.height;
    if (image.value.len != 0) {
        if (!image.value.data) {
            throw std::runtime_error("Typst core returned a null image with nonzero length");
        }
        result.pixels.assign(image.value.data, image.value.data + image.value.len);
    }
    return result;
}

std::string Session::pageSvg(std::size_t page) const
{
    Buffer svg;
    Buffer error;
    checkStatus(typstcore_page_svg(impl_->session, page, &svg.value, &error.value), error);
    return svg.string();
}

bool Session::exportPdf(const std::filesystem::path& path)
{
    impl_->lastError.clear();
    const auto utf8 = pathUtf8(path);
    Buffer error;
    const auto status = typstcore_export_pdf(impl_->session, utf8.c_str(), &error.value);
    if (status == TYPSTCORE_INVALID_STATE) {
        impl_->lastError = error.string();
        if (impl_->lastError.empty()) {
            impl_->lastError = "current source has not compiled successfully";
        }
        return false;
    }
    // IO errors carry a useful path/system message; surface them as exceptions.
    checkStatus(status, error);
    return true;
}

std::string Session::lastError() const
{
    return impl_->lastError;
}

Metadata Session::metadata() const
{
    Buffer json;
    Buffer error;
    checkStatus(typstcore_metadata(impl_->session, &json.value, &error.value), error);
    const auto value = Json::parse(json.string());
    Metadata result;
    result.fingerprint = value.at("fingerprint").get<std::uint64_t>();
    for (const auto& entry : value.at("outline")) {
        result.outline.push_back({entry.at("level").get<std::size_t>(),
                                  entry.at("title").get<std::string>(), position(entry)});
    }
    if (const auto labels = value.find("labels"); labels != value.end() && !labels->is_null()) {
        for (const auto& entry : *labels) {
            result.labels.push_back({entry.at("name").get<std::string>(), position(entry)});
        }
    }
    return result;
}

std::vector<Diagnostic> Session::diagnostics() const
{
    return impl_->diagnostics;
}

std::string Session::typstVersion()
{
    Buffer version;
    checkStatus(typstcore_typst_version(&version.value), version);
    return version.string();
}

std::uint32_t Session::abiVersion()
{
    return typstcore_abi_version();
}

std::vector<HighlightSpan> Session::highlight(std::string_view utf8)
{
    Buffer json;
    Buffer error;
    checkStatus(typstcore_highlight(reinterpret_cast<const std::uint8_t*>(utf8.data()),
                                   utf8.size(), &json.value, &error.value), error);
    const auto value = Json::parse(json.string());
    std::vector<HighlightSpan> result;
    for (const auto& span : value.at("spans")) {
        result.push_back({span.at("start").get<std::size_t>(),
                          span.at("end").get<std::size_t>(),
                          span.at("kind").get<std::string>()});
    }
    return result;
}

} // namespace typstcore
