#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <memory>
#include <vector>

namespace wave {
// Value snapshot consumed by the renderer. All offsets are UTF-16 units.
struct Verse {
    std::wstring text;
    std::optional<int64_t> startMs;
};
using Verses=std::vector<Verse>;
struct LyricsPanel {
    std::wstring label, previous, current, next;
    uint32_t start{}, length{};
    int offset{};
    bool message{};
    uint64_t session{}, track{};
    std::optional<int64_t> previousMs, currentMs, nextMs;
    std::shared_ptr<const Verses> verses;
    std::optional<size_t> activeRow, nextRow;
    int64_t totalOffset{};
    bool operator==(LyricsPanel const&) const = default;
};
constexpr int panelHeight=126;
}
