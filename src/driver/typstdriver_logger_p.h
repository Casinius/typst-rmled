// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "rust/cxx.h"
#include "typstdriver/engine.hpp"

#include <cstdint>
#include <vector>

namespace katvan::typstdriver {

enum class LogCategory : std::uint8_t;

class LoggerProxy {
public:
    explicit LoggerProxy(std::vector<::typstdriver::Diagnostic>* sink);

    void logNote(LogCategory category, rust::Str message) const;
    void logWarning(LogCategory category, rust::Str message, rust::Str file,
                    std::int64_t startLine, std::int64_t startCol,
                    std::int64_t endLine, std::int64_t endCol, rust::Vec<rust::Str> hints) const;
    void logError(LogCategory category, rust::Str message, rust::Str file,
                  std::int64_t startLine, std::int64_t startCol,
                  std::int64_t endLine, std::int64_t endCol, rust::Vec<rust::Str> hints) const;

private:
    void append(::typstdriver::Severity severity, LogCategory category,
                rust::Str message, rust::Str file, std::int64_t startLine,
                std::int64_t startCol, std::int64_t endLine, std::int64_t endCol,
                const rust::Vec<rust::Str>& hints) const;

    std::vector<::typstdriver::Diagnostic>* sink_;
};

} // namespace katvan::typstdriver
