#pragma once

#include "wave/lyrics/types.h"

#include <string_view>

namespace wave::lyrics {

/// Parses LRC (standard, millisecond, multi-timestamp, enhanced word-level) text.
/// Falls back to SyncKind::plain if no valid timestamps exist and plain lines are present.
[[nodiscard]] ParseResult parse_lrc(std::string_view input, const ParseOptions& options = {});

/// Parses unsynchronized plain-text lyrics without interpreting LRC tag syntax.
[[nodiscard]] ParseResult parse_plain(std::string_view input, const ParseOptions& options = {});

/// Automatically detects whether input contains LRC timestamps/metadata or plain text.
[[nodiscard]] ParseResult parse_auto(std::string_view input, const ParseOptions& options = {});

} // namespace wave::lyrics
