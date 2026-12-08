// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "compile_worker.hpp"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>
#include <chrono>
#include <filesystem>
#include <string>

namespace studio {
struct Arguments {
    bool selfTest = false;
    std::filesystem::path screenshot;
    std::filesystem::path demo = std::filesystem::path(TYPST_RMLUI_DEMO_DIR) / "main.typ";
};

class App : public Rml::EventListener {
public:
    explicit App(Arguments arguments);
    ~App();
    int run();
    void ProcessEvent(Rml::Event& event) override;
    bool keyDown(Rml::Input::KeyIdentifier key, int modifiers, bool priority);
private:
    void initialize();
    bool frame(const std::filesystem::path& capture = {});
    void pollEditor();
    void applyResult(WorkerResult result);
    void rebuildGutter();
    void rebuildHighlight();
    void syncHighlightScroll();
    void updateCursor();
    void jumpTo(std::size_t line, std::size_t column = 0);
    void insert(const std::string& action);
    void compileNow();
    void openFile(const std::filesystem::path& file);
    void save();
    void chooseOpen();
    void choosePdf();
    void zoomBy(double delta);
    void navigatePage(int delta);
    void setStatus(const std::string& text, bool error = false);
    void text(const char* id, const std::string& content);
    Rml::Element* element(const char* id) const;
    bool waitForCompile(std::uint64_t generation);
    void capturePng(const std::filesystem::path& path);
    int selfTest();

    Arguments arguments_;
    CompileWorker worker_;
    Rml::Context* context_ = nullptr;
    Rml::ElementDocument* document_ = nullptr;
    Rml::ElementFormControlTextArea* editor_ = nullptr;
    bool backendReady_ = false, rmlReady_ = false;
    bool running_ = true, sidebarVisible_ = true, compiling_ = false;
    bool lastCompileSuccess_ = false, exportDone_ = false, exportSuccess_ = false;
    bool dirty_ = false;
    std::uint64_t generation_ = 0, compiledGeneration_ = 0;
    std::size_t compileResults_ = 0, renderResults_ = 0;
    double renderedZoom_ = 0;
    std::size_t totalPages_ = 0, visiblePages_ = 0, currentPage_ = 0;
    double zoom_ = 0.8;
    float gutterScroll_ = -1;
    std::filesystem::path currentFile_;
    std::string source_, savedSource_, highlightedSource_;
    int selectionStart_ = 0, selectionEnd_ = 0;
};
} // namespace studio
