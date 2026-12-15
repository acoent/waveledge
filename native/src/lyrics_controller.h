#pragma once
#include "model.h"
#include "settings.h"
#include "lyrics_panel.h"
#include <wave/lyrics/lyrics.h>
#include <mutex>

namespace wave {
struct GapPolicy {
    lyrics::Timestamp minimum{5000};
    void present(LyricsPanel&,lyrics::LyricsDocument const&,lyrics::TimelineSnapshot const&,
                 std::optional<lyrics::Timestamp> duration) const;
};
class LyricsController {
    struct Mailbox {
        std::mutex lock;
        uint64_t epoch{};
        std::optional<lyrics::LyricsResult> result;
    };
    std::shared_ptr<Mailbox> box=std::make_shared<Mailbox>();
    std::function<void()> wake;
    lyrics::LyricsService service;
    lyrics::LyricsSynchronizer cursor;
    lyrics::TrackIdentity active;
    LyricsOptions options;
    std::optional<lyrics::LyricsStatus> status;
    uint64_t offsetSession{}, offsetTrack{};
    int manualMs{};
    size_t page{};
    std::shared_ptr<const Verses> verses;
    bool closed{};
    void clear();
public:
    explicit LyricsController(std::function<void()> notify={},
        std::vector<std::shared_ptr<lyrics::ILyricsProvider>> providers={});
    ~LyricsController() { shutdown(); }
    void shutdown();
    void scroll(int direction);
    void adjust(State const&,int delta); // zero resets the current recording
    GapPolicy gaps;
    LyricsPanel panel;
    std::optional<unsigned> delay;
    // UI thread only. Visible means at least one lyric view needs updates.
    void update(State const&, LyricsOptions const&, Time, bool visible);
};
}
