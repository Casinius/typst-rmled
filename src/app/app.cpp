// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.hpp"
#include "config.h"
#include "preview_page.hpp"
#include <RmlUi/Debugger.h>
#include <RmlUi_Backend.h>
#include <RmlUi_Renderer_GL3.h>
#include <SDL.h>
#include <SDL_image.h>
#include <SDL_opengl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

namespace studio {
namespace {
App* activeApp = nullptr;
bool onKey(Rml::Context*, Rml::Input::KeyIdentifier key, int mods, float, bool priority) {
    return activeApp ? activeApp->keyDown(key, mods, priority) : true;
}
std::string escape(const std::string& value) {
    std::string result;
    for (char c : value) {
        switch (c) {
        case '&': result += "&amp;"; break;
        case '<': result += "&lt;"; break;
        case '>': result += "&gt;"; break;
        case '"': result += "&quot;"; break;
        default: result += c;
        }
    }
    return result;
}
// The highlight layer lays text out with white-space: nowrap, which would
// collapse runs of spaces. Emit each one as a non-breaking space so the
// highlighted glyphs stay on the textarea's fixed-width columns.
std::string preserveSpaces(std::string text) {
    std::string result;
    result.reserve(text.size());
    for (char c : text) {
        if (c == ' ') result += "&#160;";
        else result += c;
    }
    return result;
}

std::string escapeHighlightText(const std::string& value) {
    std::string result;
    std::size_t start = 0;
    while (start < value.size()) {
        const auto newline = value.find('\n', start);
        if (newline == std::string::npos) {
            result += preserveSpaces(escape(value.substr(start)));
            break;
        }
        result += preserveSpaces(escape(value.substr(start, newline - start)));
        result += "<br/>";
        start = newline + 1;
    }
    return result;
}
std::string readFile(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot open " + file.string());
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
// Selection offsets in RmlUi are Unicode scalar values, not UTF-8 byte offsets.
std::size_t byteOffset(const std::string& value, int characters) {
    std::size_t offset = 0;
    for (int count = 0; offset < value.size() && count < characters; ++offset) {
        if ((static_cast<unsigned char>(value[offset]) & 0xc0) != 0x80) ++count;
        while (offset + 1 < value.size() &&
               (static_cast<unsigned char>(value[offset + 1]) & 0xc0) == 0x80) ++offset;
    }
    return offset;
}
int characterCount(const std::string& value) {
    return static_cast<int>(std::count_if(value.begin(), value.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; }));
}
bool hasZenity() {
    const char* path = std::getenv("PATH");
    if (!path) return false;
    std::istringstream dirs(path);
    std::string dir;
    while (std::getline(dirs, dir, ':'))
        if (access((std::filesystem::path(dir.empty() ? "." : dir) / "zenity").c_str(), X_OK) == 0) return true;
    return false;
}
std::string dialog(bool save) {
    // Fixed commands only: file paths and user text never enter the shell.
    const char* command = save
        ? "zenity --file-selection --save --confirm-overwrite --title='Export PDF' --filename='document.pdf' 2>/dev/null"
        : "zenity --file-selection --title='Open Typst document' --file-filter='Typst | *.typ' 2>/dev/null";
    FILE* pipe = popen(command, "r");
    if (!pipe) throw std::runtime_error("Cannot start zenity");
    std::string result;
    char buffer[1024];
    while (fgets(buffer, sizeof(buffer), pipe)) result += buffer;
    const int status = pclose(pipe);
    if (status != 0) return {};
    if (!result.empty() && result.back() == '\n') result.pop_back();
    return result;
}
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("Self-test: " + message);
}
} // namespace

App::App(Arguments arguments) : arguments_(std::move(arguments)) {}
App::~App() {
    activeApp = nullptr;
    if (document_) document_->RemoveEventListener(Rml::EventId::Click, this);
    if (rmlReady_) Rml::Shutdown();
    if (backendReady_) Backend::Shutdown();
}
Rml::Element* App::element(const char* id) const {
    auto* result = document_->GetElementById(id);
    if (!result) throw std::runtime_error(std::string("Missing UI element #") + id);
    return result;
}
void App::text(const char* id, const std::string& content) {
    auto* target = element(id);
    const auto value = escape(content);
    // RmlUi flex containers need explicit element children for text layout.
    target->SetInnerRML(target->GetTagName() == "button" ? "<span>" + value + "</span>" : value);
}
void App::setStatus(const std::string& message, bool error) {
    text("status-text", message);
    element("status-dot")->SetProperty("background-color", error ? "#B3261E" : compiling_ ? "#6750A4" : "#386A20");
}

void App::initialize() {
    if (!Backend::Initialize("Typst Studio", config::windowWidth, config::windowHeight, true))
        throw std::runtime_error(std::string("Cannot initialize SDL2/OpenGL3 window (DISPLAY=") +
            (std::getenv("DISPLAY") ? std::getenv("DISPLAY") : "unset") + "): " + SDL_GetError());
    backendReady_ = true;
    SDL_SetWindowMinimumSize(SDL_GL_GetCurrentWindow(), config::minWindowWidth, config::minWindowHeight);
    Rml::SetSystemInterface(Backend::GetSystemInterface());
    Rml::SetRenderInterface(Backend::GetRenderInterface());
    if (!Rml::Initialise()) throw std::runtime_error("RmlUi initialization failed");
    rmlReady_ = true;
    registerPreviewPage();
    for (const char* font : {"DejaVuSans.ttf", "DejaVuSans-Bold.ttf", "DejaVuSansMono.ttf", "DejaVuSansMono-Bold.ttf"})
        if (!Rml::LoadFontFace((std::filesystem::path(TYPST_RMLUI_ASSET_DIR) / "fonts" / font).string()))
            throw std::runtime_error(std::string("Cannot load font ") + font);
    context_ = Rml::CreateContext("studio", {config::windowWidth, config::windowHeight});
    if (!context_) throw std::runtime_error("Cannot create RmlUi context");
    Rml::Debugger::Initialise(context_);
    document_ = context_->LoadDocument((std::filesystem::path(TYPST_RMLUI_ASSET_DIR) / "ui.rml").string());
    if (!document_) throw std::runtime_error("Cannot load assets/ui.rml");
    editor_ = dynamic_cast<Rml::ElementFormControlTextArea*>(element("editor"));
    if (!editor_) throw std::runtime_error("Editor is not a textarea");
    editor_->SetWordWrap(false);
    document_->AddEventListener(Rml::EventId::Click, this);
    document_->Show();
    activeApp = this;
    openFile(arguments_.demo);
    context_->Update();
    editor_->Focus();
    editor_->SetSelectionRange(0, 0);
}

void App::openFile(const std::filesystem::path& file) {
    const auto absolute = std::filesystem::absolute(file).lexically_normal();
    auto newSource = readFile(absolute);
    currentFile_ = absolute;
    source_ = savedSource_ = std::move(newSource);
    dirty_ = false;
    editor_->SetValue(source_);
    // The textarea sanitizes its value (it drops '\r' and '\t'). Adopt that
    // exact text so highlight offsets, the gutter and the compiler agree with
    // the caret instead of reporting a phantom edit on the first poll.
    source_ = savedSource_ = editor_->GetValue();
    undo_.clear();
    lastEditAt_ = undoGroupStart_ = {};
    restoring_ = false;
    rebuildHighlight();
    editor_->SetScrollTop(0);
    selectionStart_ = selectionEnd_ = 0;
    element("pages")->SetInnerRML("");
    element("outline-list")->SetInnerRML("");
    element("labels-list")->SetInnerRML("");
    element("diagnostics-list")->SetInnerRML("");
    totalPages_ = visiblePages_ = currentPage_ = 0;
    text("file-chip", currentFile_.filename().string());
    text("editor-tab", currentFile_.filename().string());
    rebuildGutter();
    compiling_ = true;
    setStatus("Compiling…");
    worker_.openProject(currentFile_, source_, ++generation_, zoom_);
}

void App::rebuildGutter() {
    const std::size_t lines = 1 + std::count(source_.begin(), source_.end(), '\n');
    std::string rml;
    for (std::size_t i = 1; i <= lines; ++i) rml += "<div>" + std::to_string(i) + "</div>";
    element("gutter-lines")->SetInnerRML(rml);
    gutterScroll_ = -1;
}
void App::rebuildHighlight() {
    if (source_.empty()) {
        element("highlight-text")->SetInnerRML("");
        highlightedSource_ = source_;
        return;
    }

    std::string rml;
    try {
        const auto spans = typstcore::Session::highlight(source_);
        std::size_t cursor = 0;
        for (const auto& span : spans) {
            if (span.start > span.end || span.end > source_.size() || span.start < cursor)
                throw std::runtime_error("Invalid syntax highlight span");
            rml += escapeHighlightText(source_.substr(cursor, span.start - cursor));
            const auto content = escapeHighlightText(source_.substr(span.start, span.end - span.start));
            const bool validKind = !span.kind.empty() && std::all_of(span.kind.begin(), span.kind.end(), [](unsigned char c) {
                return (c >= 'a' && c <= 'z') || c == '-';
            });
            if (validKind) rml += "<span class=\"" + span.kind + "\">" + content + "</span>";
            else rml += content;
            cursor = span.end;
        }
        rml += escapeHighlightText(source_.substr(cursor));
    } catch (...) {
        rml = escapeHighlightText(source_);
    }
    element("highlight-text")->SetInnerRML(rml);
    highlightedSource_ = source_;
}
void App::syncHighlightScroll() {
    const float x = editor_->GetScrollLeft();
    const float y = editor_->GetScrollTop();
    auto* highlight = element("highlight-text");
    highlight->SetProperty("transform", "translate(" + std::to_string(-x) + "px, " + std::to_string(-y) + "px)");
}
void App::pollEditor() {
    const auto value = editor_->GetValue();
    if (value != source_) {
        if (!restoring_) recordUndoSnapshot();
        source_ = value;
        rebuildHighlight();
        dirty_ = source_ != savedSource_;
        text("editor-tab", currentFile_.filename().string() + (dirty_ ? "  •" : ""));
        rebuildGutter();
        compiling_ = true;
        setStatus("Compiling…");
        worker_.setSource(source_, ++generation_);
    }
    restoring_ = false;
    const float scroll = editor_->GetScrollTop();
    if (scroll != gutterScroll_) {
        gutterScroll_ = scroll;
        element("gutter-lines")->SetProperty("transform", "translateY(" + std::to_string(-scroll) + "px)");
    }
    updateCursor();
}
void App::updateCursor() {
    editor_->GetSelection(&selectionStart_, &selectionEnd_, nullptr);
    const auto offset = byteOffset(source_, selectionEnd_);
    const auto prefix = source_.substr(0, offset);
    const auto newline = prefix.rfind('\n');
    const auto column = characterCount(prefix.substr(newline == std::string::npos ? 0 : newline + 1)) + 1;
    text("status-cursor", "Ln " + std::to_string(1 + std::count(prefix.begin(), prefix.end(), '\n')) + ", Col " + std::to_string(column));
}
void App::recordUndoSnapshot() {
    const auto now = std::chrono::steady_clock::now();
    const bool newGroup = lastEditAt_ == std::chrono::steady_clock::time_point{}
        || now - lastEditAt_ > config::undoCoalesce
        || now - undoGroupStart_ > config::undoMaxGroup;
    if (newGroup) {
        // source_ and the selection still describe the state before this edit
        // because updateCursor() runs after the change is handled.
        if (undo_.size() >= config::undoLimit) undo_.pop_front();
        undo_.push_back({source_, selectionStart_, selectionEnd_});
        undoGroupStart_ = now;
    }
    lastEditAt_ = now;
}
void App::undo() {
    if (undo_.empty()) {
        setStatus("Nothing to undo");
        return;
    }
    auto snapshot = std::move(undo_.back());
    undo_.pop_back();
    restoring_ = true;
    lastEditAt_ = undoGroupStart_ = {};
    editor_->SetValue(snapshot.text);
    editor_->SetSelectionRange(snapshot.selectionStart, snapshot.selectionEnd);
    editor_->Focus();
    // Apply the restored text now so this undo is not recorded as a new edit
    // and the highlight, gutter and compile all follow the restored state.
    pollEditor();
}
void App::jumpTo(std::size_t line, std::size_t column) {
    std::size_t offset = 0;
    for (std::size_t n = 0; n < line && offset < source_.size(); ++n) {
        const auto next = source_.find('\n', offset);
        offset = next == std::string::npos ? source_.size() : next + 1;
    }
    auto end = source_.find('\n', offset);
    if (end == std::string::npos) end = source_.size();
    offset += byteOffset(source_.substr(offset, end - offset), static_cast<int>(column));
    const int position = characterCount(source_.substr(0, offset));
    editor_->Focus();
    editor_->SetSelectionRange(position, position);
    editor_->SetScrollTop(std::max(0.f, static_cast<float>(line) * config::editorLineHeight - editor_->GetClientHeight() * 0.35f));
    updateCursor();
}

void App::applyResult(WorkerResult result) {
    if (result.generation != generation_) return;
    if (result.exported) {
        exportDone_ = true;
        exportSuccess_ = result.exportSuccess;
        setStatus(result.exportSuccess ? "PDF exported: " + result.exportPath : "PDF export failed: " + result.error, !result.exportSuccess);
        return;
    }
    const bool hasPreview = totalPages_ > 0 && visiblePages_ > 0;
    if (!result.version.empty()) text("status-version", "Typst " + result.version);
    if (result.compiled) {
        ++compileResults_;
        compiledGeneration_ = result.generation;
        lastCompileSuccess_ = result.success;
        compiling_ = false;
        text("status-time", std::to_string(static_cast<int>(std::round(result.elapsedMs))) + " ms");
        std::size_t errors = 0;
        std::size_t problems = 0;
        std::size_t shown = 0;
        auto* list = element("diagnostics-list");
        list->SetInnerRML("");
        for (const auto& diagnostic : result.diagnostics) {
            ++shown;
            ++problems;
            const bool error = diagnostic.severity == typstcore::Severity::Error;
            if (error) ++errors;
            auto item = document_->CreateElement("button");
            item->SetClass("diagnostic", true);
            item->SetClass(error ? "error" : "warning", true);
            const std::string severity = error ? "ERROR" : "WARNING";
            std::string location = (diagnostic.file.empty() || diagnostic.file == "MAIN")
                ? currentFile_.filename().string() : diagnostic.file;
            if (diagnostic.range) {
                location += ":" + std::to_string(diagnostic.range->start.line + 1) + ":" + std::to_string(diagnostic.range->start.column + 1);
                item->SetAttribute("data-line", static_cast<int>(diagnostic.range->start.line));
                item->SetAttribute("data-column", static_cast<int>(diagnostic.range->start.column));
            }
            item->SetInnerRML("<div class='severity'>" + severity + "</div><div>" + escape(location) + "</div><div>" + escape(diagnostic.message) + "</div>");
            list->AppendChild(std::move(item));
        }
        if (shown == 0) list->SetInnerRML("<div class='empty-state'>● No diagnostics. Your document is ready.</div>");
        text("diagnostics-tab", "Diagnostics" + (problems ? " (" + std::to_string(problems) + ")" : ""));
        if (!result.success) {
            const std::string previewStatus = hasPreview ? "last successful preview" : "no preview";
            if (errors) {
                setStatus(std::to_string(errors) + " errors · " + previewStatus, true);
                if (!hasPreview) element("diagnostics-tab")->Click();
            } else {
                setStatus((result.error.empty() ? "Compilation failed" : result.error) + " · " + previewStatus, true);
            }
        }
        else if (!result.error.empty()) setStatus(result.error, true);
        else setStatus("Ready");
    }
    if (!result.pages.empty() && std::abs(result.zoom - zoom_) < 0.001) {
        ++renderResults_;
        renderedZoom_ = result.zoom;
        totalPages_ = result.totalPages;
        visiblePages_ = result.pages.size();
        auto* pages = element("pages");
        // Retain the scroll position when swapping zoom textures or recompiling.
        const float scroll = element("preview-scroll")->GetScrollTop();
        pages->SetInnerRML("");
        for (std::size_t i = 0; i < result.pages.size(); ++i) {
            auto wrapper = document_->CreateElement("div");
            wrapper->SetClass("page-wrapper", true);
            auto card = document_->CreateElement("div");
            card->SetClass("page-card", true);
            card->SetId("page-" + std::to_string(i));
            auto pageElement = document_->CreateElement("preview-page");
            auto* page = dynamic_cast<PreviewPage*>(pageElement.get());
            if (!page) throw std::runtime_error("preview-page factory registration failed");
            auto& rendered = result.pages[i];
            const auto width = std::to_string(rendered.info.widthPoints * zoom_) + "dp";
            const auto height = std::to_string(rendered.info.heightPoints * zoom_) + "dp";
            wrapper->SetProperty("width", width);
            card->SetProperty("width", width);
            card->SetProperty("height", height);
            page->setPage(std::move(rendered.image), rendered.info.widthPoints, rendered.info.heightPoints, zoom_);
            card->AppendChild(std::move(pageElement));
            wrapper->AppendChild(std::move(card));
            auto label = document_->CreateElement("div");
            label->SetClass("page-label", true);
            label->SetInnerRML("PAGE " + std::to_string(rendered.info.pageNumber) + " / " + std::to_string(totalPages_));
            wrapper->AppendChild(std::move(label));
            pages->AppendChild(std::move(wrapper));
        }
        element("preview-scroll")->SetScrollTop(scroll);
        text("status-pages", std::to_string(totalPages_) + (totalPages_ == 1 ? " page" : " pages") +
            (totalPages_ > config::previewPageLimit ? " · first " + std::to_string(config::previewPageLimit) + " rendered" : ""));
    }
    if (result.compiled && result.success) {
        auto* outline = element("outline-list");
        outline->SetInnerRML("");
        for (const auto& entry : result.metadata.outline) {
            auto item = document_->CreateElement("button");
            item->SetClass("outline-entry", true);
            item->SetProperty("font-weight", entry.level <= 1 ? "500" : "400");
            item->SetProperty("padding-left", std::to_string(12 + (entry.level > 0 ? entry.level - 1 : 0) * 16) + "dp");
            item->SetInnerRML(escape(entry.title));
            if (entry.position) {
                item->SetAttribute("data-line", static_cast<int>(entry.position->line));
                item->SetAttribute("data-column", static_cast<int>(entry.position->column));
            } else item->SetClass("unlocated", true);
            outline->AppendChild(std::move(item));
        }
        auto* labels = element("labels-list");
        labels->SetInnerRML("");
        for (const auto& entry : result.metadata.labels) {
            auto item = document_->CreateElement("button");
            item->SetClass("label-entry", true);
            item->SetInnerRML(escape("<" + entry.name + ">"));
            if (entry.position) {
                item->SetAttribute("data-line", static_cast<int>(entry.position->line));
                item->SetAttribute("data-column", static_cast<int>(entry.position->column));
            } else item->SetClass("unlocated", true);
            labels->AppendChild(std::move(item));
        }
    }
}

void App::compileNow() {
    pollEditor();
    compiling_ = true;
    setStatus("Compiling…");
    worker_.setSource(source_, ++generation_, true);
}
void App::save() {
    try {
        std::ofstream output(currentFile_, std::ios::binary | std::ios::trunc);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output << editor_->GetValue();
        output.close();
        savedSource_ = editor_->GetValue();
        dirty_ = false;
        text("editor-tab", currentFile_.filename().string());
        setStatus("Saved " + currentFile_.filename().string());
    } catch (const std::exception& error) { setStatus("Save failed: " + std::string(error.what()), true); }
}
void App::chooseOpen() {
    if (!hasZenity()) { setStatus("Open requires zenity (not found in PATH)", true); return; }
    const auto path = dialog(false);
    if (!path.empty()) {
        try { openFile(path); }
        catch (const std::exception& error) { setStatus(error.what(), true); }
    }
}
void App::choosePdf() {
    std::filesystem::path target;
    if (hasZenity()) {
        target = dialog(true);
        if (target.empty()) return;
    } else target = currentFile_.parent_path() / "out" / (currentFile_.stem().string() + ".pdf");
    try {
        if (!target.parent_path().empty()) std::filesystem::create_directories(target.parent_path());
        pollEditor();
        exportDone_ = false;
        worker_.exportPdf(target, generation_);
        setStatus("Exporting PDF…");
    } catch (const std::exception& error) { setStatus(error.what(), true); }
}
void App::zoomBy(double delta) {
    const double zoom = std::clamp(std::round((zoom_ + delta) / config::zoomStep) * config::zoomStep, config::minZoom, config::maxZoom);
    if (zoom == zoom_) return;
    pollEditor();
    zoom_ = zoom;
    text("zoom-label", std::to_string(static_cast<int>(std::round(zoom_ * 100))) + "%");
    // Generation identifies source/project state. Zoom has a separate result.zoom
    // guard, so it cannot hide a just-finished compile result for the same source.
    worker_.setZoom(zoom_, generation_);
}
void App::navigatePage(int delta) {
    if (!visiblePages_) return;
    currentPage_ = static_cast<std::size_t>(std::clamp(static_cast<int>(currentPage_) + delta, 0, static_cast<int>(visiblePages_ - 1)));
    if (auto* page = document_->GetElementById("page-" + std::to_string(currentPage_))) page->ScrollIntoView(true);
}
void App::insert(const std::string& action) {
    int start = 0, end = 0;
    std::string selected;
    editor_->GetSelection(&start, &end, &selected);
    std::string prefix, suffix;
    if (action == "h1") prefix = "= ";
    else if (action == "h2") prefix = "== ";
    else if (action == "bold") { prefix = "*"; suffix = "*"; }
    else if (action == "italic") { prefix = "_"; suffix = "_"; }
    else if (action == "list") prefix = "- ";
    else if (action == "math") { prefix = "$ "; suffix = " $"; }
    else if (action == "code") { prefix = "`"; suffix = "`"; }
    else if (action == "table") {
        prefix = "#table(\n  columns: (1fr, 1fr),\n  [Heading], [Value],\n  [Item], [";
        suffix = "],\n)\n";
    }
    auto value = editor_->GetValue();
    const auto beginByte = byteOffset(value, start), endByte = byteOffset(value, end);
    value.replace(beginByte, endByte - beginByte, prefix + selected + suffix);
    editor_->SetValue(value);
    editor_->Focus();
    const int from = start + characterCount(prefix);
    editor_->SetSelectionRange(from, from + characterCount(selected));
    pollEditor();
}

void App::ProcessEvent(Rml::Event& event) {
    auto* target = event.GetTargetElement();
    while (target && target != document_) {
        if (target->HasAttribute("data-line")) {
            jumpTo(target->GetAttribute<int>("data-line", 0), target->GetAttribute<int>("data-column", 0));
            return;
        }
        const auto id = target->GetId();
        if (id == "save") { save(); return; }
        if (id == "open") { chooseOpen(); return; }
        if (id == "compile") { compileNow(); return; }
        if (id == "pdf") { choosePdf(); return; }
        if (id == "toggle-sidebar") {
            sidebarVisible_ = !sidebarVisible_;
            element("sidebar")->SetClass("hidden", !sidebarVisible_);
            return;
        }
        if (id == "zoom-in" || id == "zoom-out") { zoomBy(id == "zoom-in" ? config::zoomStep : -config::zoomStep); return; }
        if (id == "prev-page" || id == "next-page") { navigatePage(id == "next-page" ? 1 : -1); return; }
        if (id.rfind("insert-", 0) == 0) { insert(id.substr(7)); return; }
        if (id == "outline-tab" || id == "labels-tab") {
            const bool outline = id == "outline-tab";
            element("outline-tab")->SetClass("active", outline);
            element("labels-tab")->SetClass("active", !outline);
            element("outline-list")->SetClass("hidden", !outline);
            element("labels-list")->SetClass("hidden", outline);
            return;
        }
        if (id == "preview-tab" || id == "diagnostics-tab") {
            const bool preview = id == "preview-tab";
            element("preview-tab")->SetClass("active", preview);
            element("diagnostics-tab")->SetClass("active", !preview);
            element("preview-scroll")->SetClass("hidden", !preview);
            element("diagnostics-list")->SetClass("hidden", preview);
            return;
        }
        target = target->GetParentNode();
    }
}
bool App::keyDown(Rml::Input::KeyIdentifier key, int modifiers, bool priority) {
    if (!priority) return true;
    if (key == Rml::Input::KI_F8) {
        Rml::Debugger::SetVisible(!Rml::Debugger::IsVisible());
        return false;
    }
    if (modifiers & Rml::Input::KM_CTRL) {
        if (key == Rml::Input::KI_S) { save(); return false; }
        if (key == Rml::Input::KI_O) { chooseOpen(); return false; }
        if (key == Rml::Input::KI_RETURN) { compileNow(); return false; }
        if (key == Rml::Input::KI_Z && !(modifiers & Rml::Input::KM_SHIFT)) { undo(); return false; }
    }
    // RmlUi normally treats Tab as focus navigation; explicitly prevent insertion.
    if (key == Rml::Input::KI_TAB && context_->GetFocusElement() == editor_) return false;
    return true;
}

void App::capturePng(const std::filesystem::path& path) {
    int width = 0, height = 0;
    SDL_GL_GetDrawableSize(SDL_GL_GetCurrentWindow(), &width, &height);
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    const auto glError = glGetError();
    if (glError != GL_NO_ERROR) throw std::runtime_error("glReadPixels failed: " + std::to_string(glError));
    const std::size_t stride = static_cast<std::size_t>(width) * 4;
    for (int y = 0; y < height / 2; ++y)
        std::swap_ranges(pixels.begin() + y * stride, pixels.begin() + (y + 1) * stride, pixels.begin() + (height - y - 1) * stride);
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), width, height, 32, static_cast<int>(stride), SDL_PIXELFORMAT_RGBA32);
    if (!surface) throw std::runtime_error(SDL_GetError());
    const int status = IMG_SavePNG(surface, path.c_str());
    SDL_FreeSurface(surface);
    if (status != 0) throw std::runtime_error(std::string("PNG save failed: ") + IMG_GetError());
    std::cout << "Screenshot: " << path << " (" << width << "x" << height << ")\n";
}
bool App::frame(const std::filesystem::path& capture) {
    running_ = Backend::ProcessEvents(context_, onKey);
    pollEditor();
    syncHighlightScroll();
    for (auto& result : worker_.takeResults()) applyResult(std::move(result));
    context_->Update();
    Backend::BeginFrame();
    context_->Render();
    if (capture.empty()) Backend::PresentFrame();
    else {
        // EndFrame resolves RmlUi's offscreen layers to GL_BACK before capture.
        static_cast<RenderInterface_GL3*>(Backend::GetRenderInterface())->EndFrame();
        capturePng(capture);
        SDL_GL_SwapWindow(SDL_GL_GetCurrentWindow());
    }
    return running_;
}
bool App::waitForCompile(std::uint64_t generation) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (compiledGeneration_ < generation && std::chrono::steady_clock::now() < deadline) {
        if (!frame()) throw std::runtime_error("Window closed before compilation completed");
        SDL_Delay(5);
    }
    if (compiledGeneration_ < generation) throw std::runtime_error("Compilation timeout (20 seconds)");
    return lastCompileSuccess_;
}
int App::selfTest() {
    require(waitForCompile(generation_), "initial compilation failed");
    const auto highlightRml = element("highlight-text")->GetInnerRML();
    require(highlightRml.find("typ-key") != std::string::npos,
        "initial source syntax highlighting did not include typ-key");
    require(totalPages_ > 0 && visiblePages_ > 0, "initial document has no rendered pages");
    std::cout << "PASS: initial asynchronous compilation, " << totalPages_ << " pages\n";
    const auto initial = generation_;
    editor_->SetValue("// café 你好\n" + source_);
    editor_->Focus();
    editor_->SetSelectionRange(3, 7);
    element("insert-bold")->Click();
    require(editor_->GetValue().rfind("// *café* 你好\n", 0) == 0, "toolbar insertion split Unicode selection");
    std::string selected;
    editor_->GetSelection(nullptr, nullptr, &selected);
    require(selected == "café", "toolbar did not preserve inner selection");
    frame();
    require(generation_ > initial, "editor polling did not increase generation");
    require(waitForCompile(generation_), "edited document failed to compile");
    std::cout << "PASS: editor polling, debounce and generation " << initial << " -> " << generation_ << '\n';
    std::cout << "PASS: toolbar insertion preserves Unicode selection\n";

    const auto compileCount = compileResults_;
    const auto renderCount = renderResults_;
    element("zoom-in")->Click();
    const auto zoomDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while ((renderResults_ == renderCount || std::abs(renderedZoom_ - zoom_) > 0.001) &&
           std::chrono::steady_clock::now() < zoomDeadline) { frame(); SDL_Delay(5); }
    require(renderResults_ > renderCount && std::abs(renderedZoom_ - zoom_) < 0.001, "zoom did not rerender pages");
    require(compileResults_ == compileCount, "zoom unexpectedly recompiled source");
    std::cout << "PASS: zoom button rerenders without recompilation\n";

    const auto valid = source_;
    const auto retained = visiblePages_;
    element("preview-tab")->Click();
    editor_->SetValue("#let invalid = (\n");
    frame();
    require(!waitForCompile(generation_), "invalid source unexpectedly compiled");
    require(visiblePages_ == retained, "failed compile discarded successful preview");
    require(element("preview-tab")->IsClassSet("active"), "failed compile switched away from retained preview");
    require(element("status-text")->GetInnerRML().find("errors · last successful preview") != std::string::npos,
        "failed compile did not describe retained preview");
    std::cout << "PASS: diagnostic failure retains previous preview\n";
    editor_->SetValue(valid);
    frame();
    require(waitForCompile(generation_), "restored document failed to compile");

    const auto tempRoot = std::filesystem::exists("/tmp/opencode")
        ? std::filesystem::path("/tmp/opencode") : std::filesystem::temp_directory_path();
    const auto temporary = tempRoot / ("typst-studio-selftest-" + std::to_string(getpid()));
    std::filesystem::create_directories(temporary);
    const auto png = temporary / "studio.png";
    frame(); frame(); frame(png);
    require(std::filesystem::file_size(png) > 0, "screenshot is empty");
    const auto pdf = temporary / "document.pdf";
    exportDone_ = false;
    worker_.exportPdf(pdf, generation_);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!exportDone_ && std::chrono::steady_clock::now() < deadline) { frame(); SDL_Delay(5); }
    require(exportDone_ && exportSuccess_, "PDF export failed or timed out");
    require(std::filesystem::exists(pdf) && std::filesystem::file_size(pdf) > 0, "exported PDF is empty");
    std::cout << "PASS: glReadPixels / IMG_SavePNG " << png << '\n';
    std::cout << "PASS: PDF export " << pdf << " (" << std::filesystem::file_size(pdf) << " bytes)\n";

    // Reopen to clear preview state, then fail the first accepted compilation.
    openFile(currentFile_);
    element("preview-tab")->Click();
    editor_->SetValue("#let invalid = (\n");
    frame();
    require(!waitForCompile(generation_), "initial invalid source unexpectedly compiled");
    require(totalPages_ == 0 && visiblePages_ == 0, "initial failure unexpectedly has a preview");
    require(element("diagnostics-tab")->IsClassSet("active") &&
        !element("diagnostics-list")->IsClassSet("hidden") && element("diagnostics-list")->GetNumChildren() > 0,
        "initial failure did not display diagnostics");
    require(element("status-text")->GetInnerRML().find("errors · no preview") != std::string::npos,
        "initial failure did not report no preview");
    std::cout << "PASS: initial compilation failure selects Diagnostics and reports no preview\n";

    WorkerResult internalFailure;
    internalFailure.generation = generation_;
    internalFailure.compiled = true;
    internalFailure.error = "Internal compilation failure";
    applyResult(std::move(internalFailure));
    require(element("status-text")->GetInnerRML() == "Internal compilation failure · no preview",
        "failure without diagnostics did not report no preview");
    std::cout << "PASS: failure without diagnostics reports no preview\n";

    // Undo walks back through edit groups and never grows past its cap.
    undo_.clear();
    lastEditAt_ = undoGroupStart_ = {};
    const std::string undoBase = "#let base = 1\n";
    const std::string undoEdit = undoBase + "#let changed = 2\n";
    editor_->SetValue(undoBase);
    pollEditor();
    lastEditAt_ = undoGroupStart_ = {};
    editor_->SetValue(undoEdit);
    pollEditor();
    require(undo_.size() == 2, "undo history did not capture both edit groups");
    require(!keyDown(Rml::Input::KI_Z, Rml::Input::KM_CTRL, true), "Ctrl+Z was not consumed");
    require(editor_->GetValue() == undoBase, "undo did not restore the previous edit");
    require(!keyDown(Rml::Input::KI_Z, Rml::Input::KM_CTRL, true), "second Ctrl+Z was not consumed");
    require(editor_->GetValue() != undoBase && editor_->GetValue() != undoEdit,
        "second undo did not reach the earlier text");
    std::cout << "PASS: Ctrl+Z restores edit groups\n";

    undo_.clear();
    const auto undoCapSource = source_;
    for (std::size_t i = 0; i < config::undoLimit + 10; ++i) {
        lastEditAt_ = undoGroupStart_ = {};
        source_ = std::to_string(i);
        recordUndoSnapshot();
    }
    require(undo_.size() == config::undoLimit && undo_.front().text == std::to_string(10),
        "undo history does not keep only the newest entries");
    source_ = undoCapSource;
    undo_.clear();
    lastEditAt_ = undoGroupStart_ = {};
    editor_->SetValue(source_);
    pollEditor();
    std::cout << "PASS: undo history caps at " << config::undoLimit << " entries\n";
    std::cout << "PASS: all self-tests\n";
    return 0;
}
int App::run() {
    initialize();
    if (arguments_.selfTest) return selfTest();
    if (!arguments_.screenshot.empty()) {
        waitForCompile(generation_);
        // Allow the 160 ms tab transition to finish after automatic selection.
        const auto settled = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        while (std::chrono::steady_clock::now() < settled) { frame(); SDL_Delay(5); }
        frame(arguments_.screenshot);
        return 0;
    }
    while (frame()) SDL_Delay(1);
    return 0;
}
} // namespace studio
