// SPDX-License-Identifier: GPL-3.0-or-later
#include "typstdriver/engine.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace {

void check(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template<typename Exception, typename Function>
void checkThrows(Function&& function, const char* message)
{
    try {
        function();
    } catch (const Exception&) {
        return;
    }
    throw std::runtime_error(message);
}

bool sameDiagnostics(const std::vector<typstdriver::Diagnostic>& left,
                     const std::vector<typstdriver::Diagnostic>& right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        const auto& a = left[index];
        const auto& b = right[index];
        if (a.severity != b.severity || a.category != b.category || a.message != b.message
            || a.file != b.file || a.hints != b.hints || a.range.has_value() != b.range.has_value()) {
            return false;
        }
        if (a.range && (a.range->start.line != b.range->start.line
                        || a.range->start.column != b.range->start.column
                        || a.range->end.line != b.range->end.line
                        || a.range->end.column != b.range->end.column)) {
            return false;
        }
    }
    return true;
}

struct TemporaryDirectory {
    std::filesystem::path path;

    TemporaryDirectory()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            auto candidate = std::filesystem::temp_directory_path()
                / ("typstdriver-smoke-" + std::to_string(stamp) + "-" + std::to_string(attempt));
            if (std::filesystem::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("Could not create temporary directory");
    }

    ~TemporaryDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

void checkImage(const typstdriver::Image& image)
{
    check(image.width > 0 && image.height > 0, "Rendered page must have positive dimensions");
    check(image.pixels.size() == std::size_t(image.width) * image.height * 4,
          "Rendered page must contain width * height * 4 RGBA bytes");
}

} // namespace

int main()
{
    try {
        TemporaryDirectory temporary;
        typstdriver::Options relativeOptions;
        relativeOptions.allowedPaths = {"relative"};
        checkThrows<std::invalid_argument>(
            [&] { typstdriver::Engine invalid(temporary.path, relativeOptions); },
            "Expected rejection of relative allowed paths");
        typstdriver::Engine engine(temporary.path);
        const std::string source = "#set page(width: 200pt, height: 200pt)\n= Hello\nWorld";
        engine.setSource(source);
        const auto initial = engine.compile();
        check(initial.success, "Initial compilation failed");
        check(initial.pages.size() == 1, "Expected one initial page");
        check(initial.pages[0].pageNumber == 1, "Expected one-based document page numbering");
        const auto initialSvg = engine.pageSvg(0);
        check(!initialSvg.empty(), "Expected nonempty initial SVG");
        checkImage(engine.renderPage(0));
        checkThrows<std::exception>([&] { engine.pageSvg(1); }, "Expected zero-based SVG page bounds");
        checkThrows<std::exception>([&] { engine.renderPage(1); }, "Expected zero-based render page bounds");
        checkThrows<std::exception>([&] { engine.compile("invalid timestamp"); },
                                    "Expected rejection of invalid compilation timestamp");
        checkThrows<std::invalid_argument>([&] { engine.renderPage(0, 0); },
                                           "Expected rejection of zero render scale");
        checkThrows<std::invalid_argument>(
            [&] { engine.renderPage(0, std::numeric_limits<double>::quiet_NaN()); },
            "Expected rejection of NaN render scale");
        checkThrows<std::invalid_argument>([&] { engine.applyContentEdit(2, 1, ""); },
                                           "Expected rejection of reversed edit offsets");

        const auto offset = source.find("World");
        check(offset != std::string::npos, "Could not locate edit target");
        // The entire source is ASCII, so byte offsets equal UTF-16 code unit offsets.
        engine.applyContentEdit(offset, offset + std::string("World").size(), "Typst");
        const auto edited = engine.compile();
        check(edited.success, "Compilation after edit failed");
        check(edited.pages.size() == 1, "Expected one page after edit");
        const auto editedSvg = engine.pageSvg(0);
        check(!editedSvg.empty() && editedSvg != initialSvg, "Expected SVG to change after edit");

        const auto png = temporary.path / "page.png";
        check(engine.exportToPng(png), "PNG export failed");
        check(std::filesystem::is_regular_file(png) && std::filesystem::file_size(png) > 0,
              "Expected a nonempty PNG file");
        check(sameDiagnostics(engine.diagnostics(), edited.diagnostics),
              "Export must preserve the last compilation diagnostics");

        engine.setSource("#let x = (");
        const auto failed = engine.compile();
        check(!failed.success, "Invalid source unexpectedly compiled");
        check(!failed.diagnostics.empty(), "Expected diagnostics for invalid source");
        checkImage(engine.renderPage(0));
        check(engine.pageSvg(0) == editedSvg, "Failed compilation must retain the previous document");

        engine.setSource("A😀B");
        check(engine.compile().success, "Unicode source compilation failed");
        const auto unicodeSvg = engine.pageSvg(0);
        engine.applyContentEdit(3, 4, "C");
        check(engine.compile().success, "Unicode edit compilation failed");
        const auto unicodeEditedSvg = engine.pageSvg(0);
        check(unicodeEditedSvg != unicodeSvg, "Expected UTF-16 edit to change B to C");

        const std::pair<std::size_t, std::size_t> invalidOffsets[] = {
            {5, 5}, {0, 5}, {2, 3}, {1, 2},
        };
        for (const auto& [from, to] : invalidOffsets) {
            checkThrows<std::exception>([&] { engine.applyContentEdit(from, to, "X"); },
                                        "Expected rejection of invalid UTF-16 edit offsets");
            check(engine.compile().success, "Rejected edit must leave valid source intact");
            check(engine.pageSvg(0) == unicodeEditedSvg,
                  "Rejected edit must not alter the successful source");
        }

        std::cout << "PASS: compile, render, UTF-16 edits, SVG, PNG, diagnostics, and retained document\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
