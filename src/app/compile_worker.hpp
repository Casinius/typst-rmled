// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <typstdriver/engine.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace studio {

struct RenderedPage {
    typstdriver::PageInfo info;
    typstdriver::Image image;
};

struct WorkerResult {
    std::uint64_t generation = 0;
    bool compiled = false;
    bool success = false;
    double elapsedMs = 0;
    double zoom = 1;
    std::vector<RenderedPage> pages;
    std::vector<typstdriver::Diagnostic> diagnostics;
    typstdriver::Metadata metadata;
    std::string version;
    std::string error;
    std::size_t totalPages = 0;
    bool exported = false;
    bool exportSuccess = false;
    std::string exportPath;
};

// Engine calls, including construction and destruction, run on one worker.
// The app must discard obsolete generations and replace its preview only for a
// successful non-export result; failed results intentionally contain no pages.
class CompileWorker {
public:
    CompileWorker();
    ~CompileWorker();
    CompileWorker(const CompileWorker&) = delete;
    CompileWorker& operator=(const CompileWorker&) = delete;

    void openProject(std::filesystem::path file, std::string source,
                     std::uint64_t generation, double zoom);
    void setSource(std::string source, std::uint64_t generation, bool immediate = false);
    void setZoom(double zoom, std::uint64_t generation);
    void exportPdf(std::filesystem::path path, std::uint64_t generation);
    std::vector<WorkerResult> takeResults();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace studio
