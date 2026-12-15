#include "events.h"
#include "audio.h"
#include <windows.h>
#include <wincodec.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace wave {
namespace {
using namespace winrt::Windows::Media::Control;
using namespace winrt::Windows::Storage::Streams;
using namespace std::chrono_literals;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
using Session = GlobalSystemMediaTransportControlsSession;
using Playback = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using winrt::check_hresult;

template<class T> auto read(T op, std::stop_token stop) {
    std::stop_callback cancel(stop, [&]() noexcept { try { op.Cancel(); } catch (...) {} });
    if (op.wait_for(4s) == winrt::Windows::Foundation::AsyncStatus::Started) {
        op.Cancel();
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    return op.GetResults();
}
template<class T> struct Close {
    T object;
    ~Close() { try { object.Close(); } catch (...) {} }
};

std::shared_ptr<Cover> decode(IRandomAccessStreamReference const& ref, std::stop_token stop) {
    if (!ref) return {};
    auto input = read(ref.OpenReadAsync(), stop);
    if (!input) return {};
    Close stream{input};
    auto size = input.Size();
    if (!size || size > 4*1024*1024) return {};
    DataReader reader(input.GetInputStreamAt(0));
    Close guard{reader};
    if (read(reader.LoadAsync(static_cast<unsigned>(size)), stop) != size) return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    reader.ReadBytes(bytes);

    auto factory = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    winrt::com_ptr<IWICStream> source;
    check_hresult(factory->CreateStream(source.put()));
    check_hresult(source->InitializeFromMemory(bytes.data(), static_cast<DWORD>(size)));
    winrt::com_ptr<IWICBitmapDecoder> decoder;
    check_hresult(factory->CreateDecoderFromStream(source.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put()));
    winrt::com_ptr<IWICBitmapFrameDecode> frame;
    check_hresult(decoder->GetFrame(0, frame.put()));
    UINT w{}, h{};
    check_hresult(frame->GetSize(&w,&h));
    if (!w || !h || w>4096 || h>4096) return {};
    const auto side = std::min(w,h);
    WICRect rect{int((w-side)/2), int((h-side)/2), int(side), int(side)};
    winrt::com_ptr<IWICBitmapClipper> crop;
    check_hresult(factory->CreateBitmapClipper(crop.put()));
    check_hresult(crop->Initialize(frame.get(), &rect));
    winrt::com_ptr<IWICBitmapScaler> scale;
    check_hresult(factory->CreateBitmapScaler(scale.put()));
    check_hresult(scale->Initialize(crop.get(), Cover::size, Cover::size, WICBitmapInterpolationModeFant));
    winrt::com_ptr<IWICBitmapSource> pixels;
    check_hresult(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, scale.get(), pixels.put()));
    auto art = std::make_shared<Cover>();
    constexpr UINT count = Cover::size*Cover::size*4;
    art->bgra.resize(count);
    check_hresult(pixels->CopyPixels(nullptr, Cover::size*4, count, art->bgra.data()));
    return art;
}

// The Windows media session is agile. Only the session reference crosses
// apartments. Stream readers and WIC objects stay on this worker.
class Loader {
    std::mutex lock;
    std::condition_variable_any cv;
    Session queued{nullptr};
    uint64_t revision{};
    std::shared_ptr<Signals> events;
    std::jthread worker;
    void run(std::stop_token stop) {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment { ~Apartment(){ winrt::uninit_apartment(); } } apartment;
        while (!stop.stop_requested()) {
            std::unique_lock guard(lock);
            if (!cv.wait(guard,stop,[&]{return bool(queued);})) break;
            auto session = std::exchange(queued, nullptr);
            auto id = revision;
            guard.unlock();
            try {
                if (!events->current(id)) continue;
                auto props = read(session.TryGetMediaPropertiesAsync(),stop);
                if (!events->current(id) || stop.stop_requested()) continue;
                Properties result{id};
                if (props) {
                    auto singleLine = [](winrt::hstring const& raw) {
                        std::wstring out;
                        std::wstring_view sv(raw);
                        out.reserve(sv.size());
                        bool sep = false;
                        for (wchar_t ch : sv) {
                            if (ch == L'\r' || ch == L'\n') {
                                sep = !out.empty();
                            } else {
                                if (sep) {
                                    out.append(L", ");
                                    sep = false;
                                }
                                out.push_back(ch);
                            }
                        }
                        return out;
                    };
                    result.title = singleLine(props.Title());
                    result.artist = singleLine(props.Artist());
                    result.album = singleLine(props.AlbumTitle());
                    result.albumArtist = singleLine(props.AlbumArtist());
                    result.subtitle = singleLine(props.Subtitle());
                    if (result.artist.empty() && !result.albumArtist.empty()) {
                        result.artist = result.albumArtist;
                    }
                    result.track = props.TrackNumber();
                }
                events->deliver(events->properties,std::move(result));
                if (stop.stop_requested() || !events->current(id)) continue;
                auto art = props ? decode(props.Thumbnail(),stop) : nullptr;
                events->deliver(events->artwork,Artwork{id,std::move(art)});
            } catch (winrt::hresult_error const&) {
                // A disconnected provider or bad image must not stop playback events.
            }
        }
    }
public:
    explicit Loader(std::shared_ptr<Signals> signals) : events(std::move(signals)),
        worker([this](std::stop_token stop) {
            try { run(stop); }
            catch (...) { OutputDebugStringW(L"Waveledge metadata worker failed"); }
        }) {}
    void request(Session const& session, uint64_t id) {
        std::lock_guard guard(lock);
        queued = session;
        revision = id;
        cv.notify_one();
    }
};

void playback(Session const& session, State& state,bool seeking=false) {
    double speed = 1;
    Status observed = Status::unknown;
    state.caps = {};
    state.shuffle.reset();
    if (auto info = session.GetPlaybackInfo()) {
        switch (info.PlaybackStatus()) {
        case Playback::Playing: observed = Status::playing; break;
        case Playback::Paused: observed = Status::paused; break;
        case Playback::Stopped: observed = Status::stopped; break;
        case Playback::Changing: observed = Status::changing; break;
        default: break;
        }
        if (auto rate = info.PlaybackRate()) speed = rate.Value();
        if (auto ctl = info.Controls()) {
            state.caps = {ctl.IsPlayEnabled(),ctl.IsPauseEnabled(),ctl.IsPlayPauseToggleEnabled(),
                ctl.IsPreviousEnabled(),ctl.IsNextEnabled(),ctl.IsShuffleEnabled(),
                ctl.IsPlaybackPositionEnabled()};
        }
        if (state.caps.shuffle) {
            try {
                if (auto value = info.IsShuffleActive()) state.shuffle = value.Value();
            } catch (winrt::hresult_error const&) { state.caps.shuffle = false; }
        }
    }
    state.observeStatus(observed);
    std::optional<Sample> sample;
    try {
        if (auto t = session.GetTimelineProperties()) {
            auto start = t.StartTime().count(), end = t.EndTime().count();
            auto stamp = t.LastUpdatedTime().time_since_epoch().count();
            if (!state.clock.available() || stamp>=state.clock.stamp()) {
                state.start = start;
                state.end = end;
                state.minimum = t.MinSeekTime().count();
                state.maximum = t.MaxSeekTime().count();
                sample = Sample{std::max(0.,(double(t.Position().count())-double(start))/1e7),
                    std::max(0.,(double(end)-double(start))/1e7),stamp,std::chrono::steady_clock::now()};
                if (!state.clock.available())
                    sample->received=initialAnchor(*sample,winrt::clock::now().time_since_epoch().count(),
                                                   state.status,speed);
            }
        }
    } catch (winrt::hresult_error const&) {}
    if (!sample) state.caps.seek = false;
    state.observeTimeline(sample,speed,std::chrono::steady_clock::now(),seeking);
}

Source source(Session const& item) {
    std::wstring name(item.SourceAppUserModelId());
    for (auto& c:name) if (c>=L'A' && c<=L'Z') c+=32;
    return classify(name);
}

Session selected(Manager const& manager,Session const& bound) {
    return selectPlayer(manager.GetSessions(),bound,[](Session const& item) {
        try { return source(item); }
        catch (winrt::hresult_error const&) { return Source::other; }
    });
}

Source audioSource(Manager const& manager, Session const& session) {
    try {
        auto id = source(session);
        if (id==Source::other) return id;
        unsigned matches{};
        for (auto const& item:manager.GetSessions()) {
            if (source(item)==id) ++matches;
        }
        return matches==1 ? id : Source::other;
    } catch (winrt::hresult_error const&) { return Source::other; }
}

bool transport(Session const& session, Request const& r, std::stop_token stop) {
    switch (r.action) {
    case play:
        if (r.relative) return read(session.TryTogglePlayPauseAsync(),stop);
        return read(r.desired?session.TryPlayAsync():session.TryPauseAsync(),stop);
    case next: return read(session.TrySkipNextAsync(),stop);
    case previous: return read(session.TrySkipPreviousAsync(),stop);
    case seek: return read(session.TryChangePlaybackPositionAsync(r.ticks),stop);
    case shuffle: return read(session.TryChangeShuffleActiveAsync(r.desired),stop);
    default: return false;
    }
}

// Serialized on the MTA owner. The next toggle is planned only after its
// predecessor has either failed or been reconciled with a fresh observation.
bool execute(Command const& cmd, State& state, Session const& session, Manager const& manager,
             Signals& signals, uint64_t revision, std::stop_token stop) {
    auto valid = [&] {
        return !stop.stop_requested() && selected(manager,session)==session &&
            (cmd.action!=seek || signals.current(revision));
    };
    if (!cmd.targets(state) || !valid()) return false;
    bool first = true, firstMixerRead = true;
    auto deadline = std::chrono::steady_clock::now()+2s;
    auto observe = [&] {
        if (stop.stop_requested() || std::chrono::steady_clock::now()>=deadline) return false;
        if (!first) {
            std::unique_lock guard(signals.lock);
            auto pulse = signals.pulse;
            signals.cv.wait_for(guard,stop,100ms,[&]{return signals.pulse!=pulse;});
        }
        first = false;
        if (!valid()) return false;
        if (mixer(cmd.action)) {
            if (!firstMixerRead) state.audio=audioSession(audioSource(manager,session));
            firstMixerRead=false; // audioSession already read back the write
        } else playback(session,state,cmd.action==seek);
        return true;
    };
    if (cmd.action==play) {
        while (state.transitional) if (!observe()) return false;
    }
    auto send = [&](Request const& r) {
        if (!valid()) return false;
        if (mixer(r.action)) {
            auto source = audioSource(manager,session);
            AudioWrite write{cmd.audio};
            write.stillSelected = [&]{return valid() && audioSource(manager,session)==source;};
            if (r.action==volume) write.level = float(r.level);
            else write.mute = r.desired;
            if (!valid()) return false;
            state.audio = audioSession(source,&write);
            return bool(state.audio);
        }
        return transport(session,r,stop);
    };
    return dispatch(state,cmd,send,observe);
}

void observe(std::stop_token stop, Publish const& publish, std::shared_ptr<Signals> signals,
             uint64_t& serial) {
    auto changed = [signals](auto&&,auto&&){ signals->signal(false); };
    auto manager = read(Manager::RequestAsync(),stop);
    if (!manager) throw winrt::hresult_error(E_ACCESSDENIED);
    auto list = manager.SessionsChanged(winrt::auto_revoke,changed);
    Session bound{nullptr};
    Session::PlaybackInfoChanged_revoker status;
    Session::TimelinePropertiesChanged_revoker timeline;
    Session::MediaPropertiesChanged_revoker metadata;
    State state;
    Loader loader(signals);
    Properties identity;
    uint64_t loaded{}, seenTrack{};
    auto audioDue = Time::min();
    while (!stop.stop_requested()) {
        auto id = signals->next(stop,bound ? audioDue : Time::max());
        if (stop.stop_requested()) break;
        auto session = selected(manager,bound);
        if (session != bound) {
            {
                std::lock_guard guard(signals->lock);
                if (id != signals->revision) continue;
                id = ++signals->revision;
                signals->binding = ++serial;
            }
            status.revoke(); timeline.revoke(); metadata.revoke();
            bound = session;
            state.reset(session ? Status::unknown : Status::empty);
            identity = {};
            loaded = 0;
            if (session) {
                state.session = serial;
                auto tick = [signals,serial](auto&&,auto&&){signals->signal(false,serial);};
                auto media = [signals,serial](auto&&,auto&&){signals->signal(true,serial);};
                status = session.PlaybackInfoChanged(winrt::auto_revoke,tick);
                timeline = session.TimelinePropertiesChanged(winrt::auto_revoke,tick);
                metadata = session.MediaPropertiesChanged(winrt::auto_revoke,media);
            }
        }
        std::optional<Command> cmd;
        if (!session) {
            {
                std::lock_guard guard(signals->lock);
                while (signals->inbox->commands.pop()) {}
            }
            publish(state);
            continue;
        }
        if (loaded != id) {
            loaded = id;
            loader.request(session,id);
            audioDue = Time::min();
        }
        {
            std::lock_guard guard(signals->lock);
            if (id != signals->revision) continue;
            if (seenTrack != signals->trackEvents) {
                seenTrack = signals->trackEvents;
                ++state.seekFence;
                state.metadataPending=true;
            }
            if (auto props = std::exchange(signals->properties,{}); props && props->revision == id) {
                acceptProperties(state,identity,std::move(*props));
            }
            state.generation = id;
            if (auto art = std::exchange(signals->artwork,{}); art)
                state.attach(art->revision,std::move(art->pixels));
            cmd = signals->inbox->commands.pop();
        }
        playback(session,state);
        if (std::chrono::steady_clock::now()>=audioDue || (cmd && mixer(cmd->action))) {
            state.audio = audioSession(audioSource(manager,session));
            audioDue = std::chrono::steady_clock::now()+3s;
        }
        if (cmd && cmd->session==state.session) {
            bool success{};
            try { success = execute(*cmd,state,session,manager,*signals,id,stop); }
            catch (winrt::hresult_error const&) {}
            if (stop.stop_requested()) break;
            complete(state,*cmd,success);
            if (success && navigation(cmd->action)) signals->signal(true);
            if (selected(manager,session)!=session) { signals->signal(true); continue; }
        }
        if (signals->current(id)) publish(state);
    }
}
}

void follow(std::stop_token stop, Publish publish, std::shared_ptr<Inbox> inbox) noexcept {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment { ~Apartment(){ winrt::uninit_apartment(); } } apartment;
        uint64_t serial{};
        while (!stop.stop_requested()) {
            try {
                observe(stop,publish,std::make_shared<Signals>(inbox),serial);
            } catch (winrt::hresult_error const&) {
                if (stop.stop_requested()) break;
                State error;
                error.status = Status::unavailable;
                publish(error);
                std::mutex lock;
                std::unique_lock guard(lock);
                std::condition_variable_any{}.wait_for(guard,stop,5s,[]{return false;});
            }
        }
    } catch (...) {
        State error;
        error.status = Status::unavailable;
        publish(error);
    }
}
}
