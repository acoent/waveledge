#pragma once
#include "model.h"
#include <string_view>
#include <functional>

namespace wave {
enum class Source { other, desktop, store };
inline Source classify(std::wstring_view id) {
    if (id==L"spotify.exe") return Source::desktop;
    if (id==L"spotifyab.spotifymusic_zpdnekdrzrea0!spotify") return Source::store;
    return Source::other;
}
// A player is a choice of application, independent of Windows' media priority.
// Retain a bound instance if another eligible session appears. With no binding
// an ambiguous pair is safer to leave disconnected.
enum class PlayerChoice { spotify };
template<class Range,class Session,class Identify>
Session selectPlayer(Range const& sessions,Session const& bound,Identify identify,
                     PlayerChoice choice=PlayerChoice::spotify) {
    Session candidate{nullptr};
    bool ambiguous=false;
    for (auto const& item:sessions) {
        auto id=identify(item);
        if (choice==PlayerChoice::spotify && (id==Source::desktop || id==Source::store)) {
            if (bound && item==bound) return bound;
            if (candidate) ambiguous=true;
            candidate=item;
        }
    }
    return ambiguous?nullptr:candidate;
}

struct AudioMatch {
    size_t matches{};
    bool consider(Source requested, Source candidate, bool expired, bool singleProcess) {
        if (expired || requested==Source::other || requested!=candidate) return false;
        matches += singleProcess ? 1 : 2;
        return matches==1;
    }
    bool unique() const { return matches==1; }
};
struct AudioWrite {
    std::wstring instance;
    std::optional<float> level;
    std::optional<bool> mute;
    std::function<bool()> stillSelected;
    bool validFor(Audio const& a) const {
        return a && instance==a.instance && stillSelected && stillSelected() && level.has_value()!=mute.has_value() &&
               (!level || (*level>=0 && *level<=1));
    }
};
Audio audioSession(Source source, AudioWrite const* write=nullptr) noexcept;
}
