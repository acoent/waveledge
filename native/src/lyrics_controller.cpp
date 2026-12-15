#include "lyrics_controller.h"
#include <utility>

namespace wave {
using namespace lyrics;
namespace {
std::wstring wide(std::string_view s) {
    auto u=utf8_to_utf16(s);
    return {u.begin(),u.end()};
}
std::string narrow(std::wstring const& s) {
    return utf16_to_utf8(std::u16string(s.begin(),s.end()));
}
std::vector<std::shared_ptr<ILyricsProvider>> defaults() {
    LocalProviderConfig config;
    config.allow_plain_txt_fallback=true;
    return {std::make_shared<LocalLyricsProvider>(config),std::make_shared<LrcLibProvider>()};
}
}
void GapPolicy::present(LyricsPanel& p,LyricsDocument const& doc,TimelineSnapshot const& snap,
                         std::optional<Timestamp> duration) const {
    // Measure the whole silent span once conceptually, not the remaining
    // countdown or the distance between two line starts. Merge blank markers.
    auto const& lines=doc.lines;
    auto prev=snap.previous_line_index;
    auto next=snap.next_line_index;
    if (duration && snap.playback_position>=*duration) return;
    std::optional<Timestamp> start,end;
    if (!prev) start=Timestamp{0};
    else {
        auto const& line=lines[*prev];
        if (line.explicit_end && *line.explicit_end>line.start) start=line.explicit_end;
        if (*prev+1<lines.size() && lines[*prev+1].is_instrumental() &&
            (!start || lines[*prev+1].start<*start)) start=lines[*prev+1].start;
    }
    if (next) end=lines[*next].start;
    else if (duration) end=saturating_add(*duration,snap.total_offset);
    if (start && end && saturating_sub(*end,*start)>=minimum && (next || prev)) {
        p.current=L"♪";
        p.currentMs.reset();
    } else if (prev) {
        p.current=std::move(p.previous);
        p.currentMs=std::exchange(p.previousMs,std::nullopt);
        p.previous.clear();
        for (auto i=*prev;i>0;--i) {
            if (!lines[i-1].is_instrumental() && lines[i-1].start<lines[*prev].start) {
                p.previous=wide(lines[i-1].text);
                int64_t ms=(lines[i-1].start-snap.total_offset).count();
                if (ms<0) ms=0;
                if (duration && duration->count()>0 && ms>duration->count()) ms=duration->count();
                p.previousMs=ms;
                break;
            }
        }
    }
}

LyricsController::LyricsController(std::function<void()> notify,
    std::vector<std::shared_ptr<ILyricsProvider>> providers)
    : wake(std::move(notify)),service({},providers.empty()?defaults():std::move(providers)) {}

void LyricsController::clear() {
    {
        std::lock_guard guard(box->lock);
        ++box->epoch;
        box->result.reset();
    }
    service.cancel_active();
    status.reset();
    active={};
    cursor.clear();
    verses.reset();
    page=0;
}
void LyricsController::shutdown() {
    if (closed) return;
    closed=true;
    clear();
    service.shutdown();
    delay.reset();
    panel={};
}
void LyricsController::scroll(int direction) {
    if (status!=LyricsStatus::plain || !cursor.timeline()) return;
    auto n=cursor.timeline()->document().plain_lines.size();
    if (direction>0 && page+1<n) ++page;
    if (direction<0 && page) --page;
}

void LyricsController::adjust(State const& s,int delta) {
    if (!s.session || s.title.empty() || s.navigating || s.metadataPending ||
        s.session!=offsetSession || s.track!=offsetTrack) return;
    manualMs=delta?int(std::clamp<int64_t>(int64_t(manualMs)+delta,-60000,60000)):0;
}

void LyricsController::update(State const& s,LyricsOptions const& prefs,Time now,bool visible) {
    if (closed) return;
    delay.reset();
    panel={};
    if (offsetSession!=s.session || offsetTrack!=s.track) {
        offsetSession=s.session;
        offsetTrack=s.track;
        manualMs=0;
    }
    bool changed=options.online!=prefs.online || options.directory!=prefs.directory;
    options=prefs;
    bool online=prefs.enabled && prefs.online;
    if (active.session_id && (changed || !prefs.enabled || active.session_id!=s.session ||
        active.track_nonce!=s.track || s.title.empty() || s.navigating)) clear();
    service.set_online_enabled(online);
    if (!prefs.enabled || !visible) return;
    panel.message=true;
    panel.offset=manualMs;
    panel.session=s.session;
    panel.track=s.track;
    panel.label=L"LYRICS";
    if (!s.session || s.title.empty() || s.navigating || (s.metadataPending && !cursor.timeline())) {
        panel.current=L"Waiting for track…";
        return;
    }
    if (prefs.directory.empty() && (!online || s.artist.empty())) {
        panel.current=online?L"Waiting for artist…":L"Settings → Lyrics: choose a local folder or enable online lookup.";
        return;
    }
    TrackIdentity id{s.session,s.track,narrow(s.title),narrow(s.artist),narrow(s.album)};
    if (s.clock.duration()>0) id.duration=try_seconds_to_timestamp(s.clock.duration());
    // Ignore minor duration jitter and transient loss of a previously known duration.
    if (active.session_id && (active.title!=id.title || active.artist!=id.artist ||
        active.album!=id.album || (id.duration && (!active.duration ||
        std::chrono::abs(*id.duration-*active.duration)>Timestamp{2000})))) clear();
    if (!active.session_id) {
        active=id;
        LyricsRequest request{id};
        request.directory=prefs.directory;
        auto revision=box->epoch;
        try {
            service.request_active(request,[mail=box,revision,notify=wake](LyricsResult result) {
                {
                    std::lock_guard guard(mail->lock);
                    if (mail->epoch!=revision) return;
                    mail->result=std::move(result);
                }
                if (notify) notify();
            });
        } catch (...) { status=LyricsStatus::provider_unavailable; }
    }
    std::optional<LyricsResult> ready;
    {
        std::lock_guard guard(box->lock);
        ready=std::exchange(box->result,{});
    }
    if (ready && ready->requested_track.session_id==s.session &&
        ready->requested_track.track_nonce==s.track) {
        status=ready->status;
        // Start with a full three-line page when possible. Every line can
        // also become the focused row when the surrounding rows are hidden.
        if (*status==LyricsStatus::plain && ready->document && ready->document->plain_lines.size()>=3) page=1;
        if (ready->has_lyrics())
            cursor.set_timeline(std::make_shared<const LyricsTimeline>(ready->document));
    }
    if (!status) { panel.current=L"Loading lyrics…"; return; }
    switch (*status) {
    case LyricsStatus::instrumental: panel.message=false; panel.current=L"Instrumental"; return;
    case LyricsStatus::ambiguous: panel.current=L"Multiple possible matches"; return;
    case LyricsStatus::provider_unavailable: panel.current=L"Lyrics provider error"; return;
    case LyricsStatus::rate_limited: panel.current=L"Provider rate limit reached"; return;
    case LyricsStatus::not_found: case LyricsStatus::cancelled: panel.current=L"Lyrics unavailable"; return;
    default: break;
    }
    if (!cursor.timeline()) { panel.current=L"Lyrics unavailable"; return; }
    auto const& doc=cursor.timeline()->document();
    // Preserve document indices, including empty gap markers. No new timeline.
    if (!verses) {
        auto rows=std::make_shared<Verses>();
        if (*status==LyricsStatus::plain) {
            for (auto const& text:doc.plain_lines) rows->push_back({wide(text),{}});
        } else {
            for (auto const& line:doc.lines)
                rows->push_back({line.is_instrumental()?L"":wide(line.text),line.start.count()});
        }
        verses=rows;
    }
    panel.verses=verses;
    if (*status==LyricsStatus::plain) {
        panel.message=false;
        panel.label=L"PLAIN   ·   PgUp / PgDn";
        auto line=[&](size_t i){return i<doc.plain_lines.size()?wide(doc.plain_lines[i]):L"";};
        if (page) panel.previous=line(page-1);
        panel.current=line(page);
        panel.next=line(page+1);
        return;
    }
    if (!s.clock.available()) { panel.current=L"Waiting for playback time…"; return; }
    panel.message=false;
    cursor.set_manual_offset(Timestamp{manualMs});
    cursor.set_track_duration(id.duration);
    auto snap=cursor.update_seconds(s.clock.position(now));
    panel.activeRow=snap.current_line_index;
    panel.nextRow=snap.next_line_index;
    panel.totalOffset=snap.total_offset.count();
    auto cueMs=[&](Timestamp startTime) -> int64_t {
        int64_t ms=(startTime-snap.total_offset).count();
        if (ms<0) ms=0;
        if (id.duration && id.duration->count()>0 && ms>id.duration->count()) ms=id.duration->count();
        return ms;
    };
    if (snap.previous_line_index) {
        panel.previous=wide(doc.lines[*snap.previous_line_index].text);
        panel.previousMs=cueMs(doc.lines[*snap.previous_line_index].start);
    }
    if (snap.next_line_index) {
        panel.next=wide(doc.lines[*snap.next_line_index].text);
        panel.nextMs=cueMs(doc.lines[*snap.next_line_index].start);
    }
    if (snap.current_line_index) {
        auto const& line=doc.lines[*snap.current_line_index];
        panel.current=wide(line.text);
        panel.currentMs=cueMs(line.start);
        if (snap.active_word_index) {
            auto const& word=line.words[*snap.active_word_index];
            auto range=utf8_byte_range_to_utf16(line.text,word.text_offset,word.text_length);
            panel.start=range.offset;
            panel.length=range.length;
        }
    } else {
        gaps.present(panel,doc,snap,id.duration);
        if (panel.currentMs) panel.activeRow=snap.previous_line_index;
        if (!snap.next_boundary && id.duration && snap.playback_position<*id.duration)
            snap.next_boundary=id.duration;
    }
    if (snap.next_boundary && s.clock.speed()>0 &&
        (!id.duration || snap.playback_position<*id.duration)) {
        double ms=double((*snap.next_boundary-snap.playback_position).count())/s.clock.speed();
        delay=unsigned(std::clamp(std::ceil(ms),1.,86400000.));
    }
}
}
