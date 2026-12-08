// SPDX-License-Identifier: GPL-3.0-or-later
#include "compile_worker.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace studio {
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto sourceDebounce = std::chrono::milliseconds(180);
constexpr std::size_t previewPageLimit = 20;

void validateZoom(double zoom)
{
    if (!std::isfinite(zoom) || zoom <= 0)
        throw std::invalid_argument("Zoom must be positive and finite");
}
} // namespace

struct CompileWorker::Impl {
    enum class Kind { Open, Source, Zoom, Export };

    struct Request {
        Kind kind;
        std::filesystem::path path;
        std::string source;
        std::uint64_t generation = 0;
        double zoom = 1;
        bool immediate = false;
        Clock::time_point submitted = Clock::now();

        explicit Request(Kind requestKind) : kind(requestKind) {}
    };

    // This state is created and destroyed inside run(), including the Engine.
    struct State {
        std::unique_ptr<typstcore::Session> engine;
        std::filesystem::path root;
        std::string source;
        std::string version;
        std::vector<typstcore::PageInfo> pageInfo;
        std::vector<typstcore::Diagnostic> diagnostics;
        typstcore::Metadata metadata;
        std::uint64_t generation = 0;
        double zoom = 1;
        bool sourceCompiled = false;
        bool compilePending = false;
        bool renderPending = false;
        Clock::time_point deadline;
    };

    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Request> requests;
    std::vector<WorkerResult> results;
    bool stopping = false;
    std::thread thread;

    Impl() : thread([this] { run(); }) {}

    ~Impl()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            requests.clear();
        }
        cv.notify_one();
        // An in-progress synchronous Engine operation finishes before shutdown.
        thread.join();
    }

    void enqueue(Request request)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            requests.push_back(std::move(request));
        }
        cv.notify_one();
    }

    void publish(WorkerResult result)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!stopping)
            results.push_back(std::move(result));
    }

    static WorkerResult makeResult(const State& state)
    {
        WorkerResult result;
        result.generation = state.generation;
        result.zoom = state.zoom;
        result.version = state.version;
        result.totalPages = state.pageInfo.size();
        result.diagnostics = state.diagnostics;
        result.metadata = state.metadata;
        return result;
    }

    static void ensureEngine(State& state)
    {
        if (state.version.empty())
            state.version = typstcore::Session::typstVersion();
        if (!state.engine) {
            typstcore::Options options;
            options.allowPreviewPackages = false;
            options.fontPaths = {std::filesystem::path(TYPST_RMLUI_ASSET_DIR) / "fonts"};
            state.engine = std::make_unique<typstcore::Session>(state.root, options);
        }
    }

    void preview(State& state, bool compile)
    {
        const auto started = Clock::now();
        auto result = makeResult(state);
        result.compiled = compile;
        state.renderPending = false;
        if (compile) {
            state.compilePending = false;
            state.sourceCompiled = false;
        }
        try {
            ensureEngine(state);
            result.version = state.version;
            if (compile) {
                state.engine->setSource(state.source);
                auto compilation = state.engine->compile();
                state.diagnostics = std::move(compilation.diagnostics);
                result.diagnostics = state.diagnostics;
                if (!compilation.success) {
                    result.error = "Compilation failed";
                } else {
                    state.sourceCompiled = true;
                    state.pageInfo = std::move(compilation.pages);
                    state.metadata = state.engine->metadata();
                }
            }
            result.totalPages = state.pageInfo.size();
            result.metadata = state.metadata;
            // A failed compilation leaves Engine's successful document intact.
            // Do not replace the app's preview until a render succeeds in full.
            if ((!compile || state.sourceCompiled) && !state.pageInfo.empty()) {
                const auto count = std::min(state.pageInfo.size(), previewPageLimit);
                result.pages.reserve(count);
                for (std::size_t page = 0; page < count; ++page)
                    result.pages.push_back({state.pageInfo[page],
                                            state.engine->renderPage(page, state.zoom * 2.0)});
                result.success = true;
            }
        } catch (const std::exception& error) {
            result.error = error.what();
        } catch (...) {
            result.error = "Unknown preview error";
        }
        // Never expose a partially rendered document as a replacement preview.
        if (!result.success)
            result.pages.clear();
        result.elapsedMs = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        publish(std::move(result));
    }

    void exportDocument(State& state, const Request& request)
    {
        // Export is an ordering barrier: compile all preceding source edits now.
        if (state.compilePending)
            preview(state, true);

        const auto started = Clock::now();
        auto result = makeResult(state);
        result.generation = request.generation;
        result.exported = true;
        try {
            result.exportPath = request.path.string();
            if (!state.engine || !state.sourceCompiled)
                throw std::runtime_error("The current source must compile successfully before PDF export");
            result.exportSuccess = state.engine->exportPdf(request.path);
            result.diagnostics = state.engine->diagnostics();
            if (!result.exportSuccess) {
                result.error = state.engine->lastError();
                if (result.error.empty()) result.error = "PDF export requires a successful compilation";
            }
            result.success = result.exportSuccess;
        } catch (const std::exception& error) {
            result.error = error.what();
        } catch (...) {
            result.error = "Unknown PDF export error";
        }
        result.elapsedMs = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        publish(std::move(result));
    }

    void apply(State& state, Request request)
    {
        if (request.kind == Kind::Export) {
            exportDocument(state, request);
            return;
        }

        state.generation = request.generation;
        try {
            switch (request.kind) {
            case Kind::Open: {
                // Resolve relative filenames before selecting the document root.
                const auto root = request.path.empty() ? std::filesystem::path{}
                    : std::filesystem::absolute(request.path).parent_path();
                validateZoom(request.zoom);
                state.engine.reset();
                state.root = root;
                state.source = std::move(request.source);
                state.zoom = request.zoom;
                state.pageInfo.clear();
                state.diagnostics.clear();
                state.metadata = {};
                state.sourceCompiled = false;
                state.renderPending = false;
                state.compilePending = true;
                state.deadline = request.submitted;
                // Construction is deferred to preview(), on this same thread.
                break;
            }
            case Kind::Source:
                state.source = std::move(request.source);
                state.sourceCompiled = false;
                state.compilePending = true;
                state.deadline = request.submitted
                    + (request.immediate ? Clock::duration::zero() : sourceDebounce);
                break;
            case Kind::Zoom:
                validateZoom(request.zoom);
                state.zoom = request.zoom;
                state.renderPending = !state.pageInfo.empty();
                break;
            case Kind::Export:
                break;
            }
        } catch (const std::exception& error) {
            auto result = makeResult(state);
            result.error = error.what();
            publish(std::move(result));
        } catch (...) {
            auto result = makeResult(state);
            result.error = "Unknown worker request error";
            publish(std::move(result));
        }
    }

    void run()
    {
        State state;
        for (;;) {
            std::unique_lock<std::mutex> lock(mutex);
            if (!stopping && requests.empty() && !state.renderPending) {
                const auto ready = [this] { return stopping || !requests.empty(); };
                if (state.compilePending)
                    cv.wait_until(lock, state.deadline, ready);
                else
                    cv.wait(lock, ready);
            }
            if (stopping)
                return;
            // Drain requests before choosing work, coalescing source and zoom
            // updates while preserving project changes and export ordering.
            if (!requests.empty()) {
                auto request = std::move(requests.front());
                requests.pop_front();
                lock.unlock();
                apply(state, std::move(request));
                continue;
            }
            lock.unlock();
            if (state.compilePending && Clock::now() >= state.deadline)
                preview(state, true);
            else if (state.renderPending)
                preview(state, false);
        }
    }
};

CompileWorker::CompileWorker() : impl_(std::make_unique<Impl>()) {}
CompileWorker::~CompileWorker() = default;

void CompileWorker::openProject(std::filesystem::path file, std::string source,
                                std::uint64_t generation, double zoom)
{
    Impl::Request request{Impl::Kind::Open};
    request.path = std::move(file);
    request.source = std::move(source);
    request.generation = generation;
    request.zoom = zoom;
    impl_->enqueue(std::move(request));
}

void CompileWorker::setSource(std::string source, std::uint64_t generation, bool immediate)
{
    Impl::Request request{Impl::Kind::Source};
    request.source = std::move(source);
    request.generation = generation;
    request.immediate = immediate;
    impl_->enqueue(std::move(request));
}

void CompileWorker::setZoom(double zoom, std::uint64_t generation)
{
    Impl::Request request{Impl::Kind::Zoom};
    request.generation = generation;
    request.zoom = zoom;
    impl_->enqueue(std::move(request));
}

void CompileWorker::exportPdf(std::filesystem::path path, std::uint64_t generation)
{
    Impl::Request request{Impl::Kind::Export};
    request.path = std::move(path);
    request.generation = generation;
    impl_->enqueue(std::move(request));
}

std::vector<WorkerResult> CompileWorker::takeResults()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<WorkerResult> results;
    results.swap(impl_->results);
    return results;
}

} // namespace studio
