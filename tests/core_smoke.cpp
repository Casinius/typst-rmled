/* SPDX-License-Identifier: Apache-2.0 */
#include "typstcore/session.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>

namespace {

void check(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct TemporaryDirectory {
    std::filesystem::path path;

    TemporaryDirectory()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            const auto candidate = std::filesystem::temp_directory_path()
                / ("typstcore-smoke-" + std::to_string(stamp) + "-" + std::to_string(attempt));
            if (std::filesystem::create_directory(candidate)) {
                path = candidate;
                return;
            }
        }
        throw std::runtime_error("Could not create temporary PDF directory");
    }

    ~TemporaryDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

void checkImage(const typstcore::Image& image)
{
    check(image.width > 0 && image.height > 0, "Rendered dimensions must be positive");
    check(image.pixels.size() == std::size_t(image.width) * image.height * 4,
          "Rendered pixels must contain width * height * 4 RGBA bytes");
}

} // namespace

int main()
{
    try {
#ifdef TYPSTCORE_PROJECT_DIR
        const std::filesystem::path project = TYPSTCORE_PROJECT_DIR;
#else
        const auto project = std::filesystem::absolute(std::filesystem::path(__FILE__)).parent_path().parent_path();
#endif
        const auto root = project / "demo";
        std::ifstream input(root / "main.typ", std::ios::binary);
        check(input.is_open(), "Could not open demo/main.typ");
        const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        check(!input.bad() && !source.empty(), "Could not read demo/main.typ");

        typstcore::Options options;
        options.fontPaths = {project / "assets/fonts"};
        options.allowPreviewPackages = false;
        typstcore::Session session(root, options);
        session.setSource(source);
        const auto compiled = session.compile();
        check(compiled.success, "demo/main.typ failed to compile");
        check(!compiled.pages.empty(), "Compilation must produce at least one page");
        for (const auto& page : compiled.pages) {
            check(page.widthPoints > 0 && page.heightPoints > 0, "Page dimensions must be positive");
        }
        checkImage(session.renderPage(0, 1.0));
        check(!session.pageSvg(0).empty(), "Page SVG must be nonempty");
        check(!session.metadata().outline.empty(), "Demo metadata outline must be nonempty");
        TemporaryDirectory temporary;
        const auto pdf = temporary.path / "demo.pdf";
        check(session.exportPdf(pdf), "PDF export failed");
        check(std::filesystem::is_regular_file(pdf) && std::filesystem::file_size(pdf) > 0,
              "PDF output must be a nonempty file");
        std::cout << "PASS: demo compilation, pages, RGBA rendering, SVG, metadata, and PDF export\n";

        session.setSource("#let x = (");
        const auto failed = session.compile();
        check(!failed.success, "Invalid source unexpectedly compiled");
        check(!failed.diagnostics.empty(), "Invalid source must report diagnostics");
        const auto diagnostics = session.diagnostics();
        check(diagnostics.size() == failed.diagnostics.size()
                  && diagnostics.front().message == failed.diagnostics.front().message,
              "Session must retain the latest compile diagnostics");
        checkImage(session.renderPage(0));
        check(!session.exportPdf(temporary.path / "invalid.pdf"),
              "PDF export must fail for the current invalid source");
        check(!session.lastError().empty(), "A rejected PDF export must preserve its reason");
        std::cout << "PASS: failed compile diagnostics, retained rendering, and rejected PDF export\n";

        const std::string highlighted = "#let x = \"hi\"";
        const auto spans = typstcore::Session::highlight(highlighted);
        bool keyword = false;
        bool string = false;
        std::size_t previousEnd = 0;
        for (const auto& span : spans) {
            check(span.start >= previousEnd && span.start < span.end && span.end <= highlighted.size(),
                  "Highlight spans must be ordered, in bounds, and non-overlapping");
            previousEnd = span.end;
            keyword = keyword || span.kind == "typ-key";
            string = string || span.kind == "typ-str";
        }
        check(keyword && string, "Highlight must include typ-key and typ-str");
        check(!typstcore::Session::typstVersion().empty(), "Typst version must be nonempty");
        check(typstcore::Session::abiVersion() == 1, "Expected ABI version 1");
        std::cout << "PASS: syntax highlighting, Typst version, and ABI version\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
