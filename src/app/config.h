// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <cstddef>

namespace studio::config {

// Window and RmlUi context.
inline constexpr int windowWidth = 1440;
inline constexpr int windowHeight = 900;
inline constexpr int minWindowWidth = 1024;
inline constexpr int minWindowHeight = 700;

// Editor.
inline constexpr double defaultZoom = 0.8;
inline constexpr double minZoom = 0.6;
inline constexpr double maxZoom = 2.0;
inline constexpr double zoomStep = 0.1;
// Line height in dp; keep in sync with #editor and #highlight-text in theme.rcss.
inline constexpr float editorLineHeight = 22.0f;

// Undo history. Edits closer together than undoCoalesce form one step, and a
// continuous group is split after undoMaxGroup so a long typing session stays
// undoable in chunks.
inline constexpr std::size_t undoLimit = 50;
inline constexpr std::chrono::milliseconds undoCoalesce{600};
inline constexpr std::chrono::milliseconds undoMaxGroup{1500};

// Compilation.
inline constexpr std::chrono::milliseconds sourceDebounce{180};
inline constexpr std::size_t previewPageLimit = 20;

} // namespace studio::config