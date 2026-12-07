// SPDX-License-Identifier: GPL-3.0-or-later
#include "typstdriver_logger_p.h"
#include "typstdriver_rs/src/bridge.rs.h"

#include <utility>

namespace katvan::typstdriver {

LoggerProxy::LoggerProxy(std::vector<::typstdriver::Diagnostic>* sink) : sink_(sink) {}

void LoggerProxy::append(::typstdriver::Severity severity, LogCategory category,
                         rust::Str message, rust::Str file, std::int64_t startLine,
                         std::int64_t startCol, std::int64_t endLine, std::int64_t endCol,
                         const rust::Vec<rust::Str>& hints) const
{
    if (!sink_) {
        return;
    }
    ::typstdriver::Diagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.category = category == LogCategory::Export
        ? ::typstdriver::LogCategory::Export : ::typstdriver::LogCategory::Compilation;
    diagnostic.message = std::string(message.data(), message.size());
    diagnostic.file = std::string(file.data(), file.size());
    if (!file.empty() && startLine >= 0 && endLine >= 0 && startCol >= 0 && endCol >= 0) {
        diagnostic.range = ::typstdriver::SourceRange {
            {static_cast<std::size_t>(startLine), static_cast<std::size_t>(startCol)},
            {static_cast<std::size_t>(endLine), static_cast<std::size_t>(endCol)}
        };
    }
    diagnostic.hints.reserve(hints.size());
    for (const auto hint : hints) {
        diagnostic.hints.emplace_back(hint.data(), hint.size());
    }
    sink_->push_back(std::move(diagnostic));
}

void LoggerProxy::logNote(LogCategory category, rust::Str message) const
{
    append(::typstdriver::Severity::Note, category, message, rust::Str(), -1, 0, -1, 0, {});
}

void LoggerProxy::logWarning(LogCategory category, rust::Str message, rust::Str file,
                             std::int64_t startLine, std::int64_t startCol,
                             std::int64_t endLine, std::int64_t endCol,
                             rust::Vec<rust::Str> hints) const
{
    append(::typstdriver::Severity::Warning, category, message, file,
           startLine, startCol, endLine, endCol, hints);
}

void LoggerProxy::logError(LogCategory category, rust::Str message, rust::Str file,
                           std::int64_t startLine, std::int64_t startCol,
                           std::int64_t endLine, std::int64_t endCol,
                           rust::Vec<rust::Str> hints) const
{
    append(::typstdriver::Severity::Error, category, message, file,
           startLine, startCol, endLine, endCol, hints);
}

} // namespace katvan::typstdriver
