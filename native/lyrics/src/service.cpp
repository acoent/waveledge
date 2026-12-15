#include "wave/lyrics/service.h"

#include <algorithm>
#include <windows.h>
#include <roapi.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <utility>

namespace wave::lyrics {
namespace {

// request_stop invokes arbitrary provider stop callbacks synchronously. Collect
// under lock, then signal only after releasing the service mutex.
struct Stops : std::vector<std::stop_source> {
    ~Stops() { for (auto& source : *this) source.request_stop(); }
};

LyricsResult make_cancelled_result(
    const TrackIdentity& track,
    ErrorCode code,
    std::string message) {
    LyricsResult r;
    r.status = LyricsStatus::cancelled;
    r.requested_track = track;
    r.error = {code, 0, std::nullopt, std::move(message)};
    return r;
}

LyricsResult make_unavailable_result(
    const TrackIdentity& track,
    ErrorCode code,
    std::string message) {
    LyricsResult r;
    r.status = LyricsStatus::provider_unavailable;
    r.requested_track = track;
    r.error = {code, 0, std::nullopt, std::move(message)};
    return r;
}

} // namespace

struct LyricsService::Impl {
    struct Waiter {
        RequestId id{};
        TrackIdentity track;
        std::optional<std::uint64_t> active_generation;
        LyricsCallback callback;
    };

    struct PendingTask {
        CacheKey key;
        LyricsRequest request;
        bool allow_online{};
        std::atomic<bool> running_online{false};
        std::stop_source stop_source;
        bool running{};
        bool cancelled{};
        std::vector<Waiter> waiters;
    };

    LyricsServiceConfig config;
    std::vector<std::shared_ptr<ILyricsProvider>> local_providers;
    std::vector<std::shared_ptr<ILyricsProvider>> online_providers;
    ClockFn clock;
    LyricsCache cache;

    mutable std::mutex mutex;
    std::condition_variable cv;
    std::atomic<bool> online_enabled{false};
    std::atomic<std::uint64_t> active_generation{0};
    bool shutting_down{false};
    RequestId next_request_id{1};

    TimePoint rate_limited_until{};
    std::uint32_t consecutive_rate_limits{0};

    std::unordered_map<CacheKey, std::shared_ptr<PendingTask>, CacheKeyHash> in_flight;
    std::deque<std::shared_ptr<PendingTask>> queue;
    std::vector<std::thread> workers;

    Impl(
        LyricsServiceConfig cfg,
        std::vector<std::shared_ptr<ILyricsProvider>> providers,
        ClockFn clock_fn)
        : config(std::move(cfg)),
          clock(clock_fn ? std::move(clock_fn) : []() { return Clock::now(); }),
          cache(config.cache_options, clock),
          online_enabled(config.online_enabled) {
        if (config.max_concurrent_requests == 0) {
            config.max_concurrent_requests = 1;
        }
        if (config.max_pending_requests == 0) {
            config.max_pending_requests = 1;
        }
        for (auto& p : providers) {
            if (!p) {
                continue;
            }
            if (p->is_online()) {
                online_providers.push_back(std::move(p));
            } else {
                local_providers.push_back(std::move(p));
            }
        }
    }

    ~Impl() {
        shutdown();
    }

    void ensure_worker_locked(std::shared_ptr<Impl> self) {
        const std::size_t desired = std::min(
            config.max_concurrent_requests,
            workers.size() + queue.size());
        while (workers.size() < desired && !shutting_down) {
            workers.emplace_back([self]() {
                self->worker_loop();
            });
        }
    }

    static void invoke_callbacks(std::vector<Waiter> waiters, const LyricsResult& base_result) {
        for (auto& w : waiters) {
            if (!w.callback) {
                continue;
            }
            LyricsResult copy = base_result;
            copy.requested_track = w.track;
            try { w.callback(std::move(copy)); }
            catch (...) { /* An observer must not terminate a retrieval worker. */ }
        }
    }

    void worker_loop() {
        // Keep the MTA alive across jobs, including overlapping JSON parses.
        struct WorkerApartment {
            HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
            ~WorkerApartment() { if (SUCCEEDED(result)) RoUninitialize(); }
        } apartment;
        for (;;) {
            std::shared_ptr<PendingTask> task;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [&]() {
                    return shutting_down || !queue.empty();
                });
                if (shutting_down) {
                    return;
                }
                task = std::move(queue.front());
                queue.pop_front();
                if (!task || task->cancelled || task->waiters.empty()) {
                    continue;
                }
                task->running = true;
            }

            LyricsResult result;
            try { result = execute_task(task); }
            catch (...) {
                result = make_unavailable_result(task->request.track, ErrorCode::invalid_request,
                                                 "Provider failed");
            }

            std::vector<Waiter> ready_waiters;
            {
                std::lock_guard lock(mutex);
                if (auto it = in_flight.find(task->key); it != in_flight.end() && it->second == task) {
                    in_flight.erase(it);
                }

                const std::uint64_t current_gen = active_generation.load(std::memory_order_acquire);
                const bool online_now = online_enabled.load(std::memory_order_acquire);

                if (!shutting_down && !task->cancelled) {
                    const bool is_online_result = (result.provider == ProviderKind::lrclib);
                    const bool is_local_hit =
                        (result.provider == ProviderKind::local_file ||
                         result.provider == ProviderKind::local_directory) &&
                        (result.has_lyrics() || result.status == LyricsStatus::instrumental);
                    if (!(is_online_result && !online_now) &&
                        result.status != LyricsStatus::cancelled &&
                        result.status != LyricsStatus::rate_limited &&
                        result.status != LyricsStatus::provider_unavailable) {
                        const CacheKey store_key = is_local_hit
                                                       ? LyricsCache::make_key(task->request, false)
                                                       : task->key;
                        cache.put(store_key, result);
                    }

                    if (is_online_result && !online_now)
                        result = make_cancelled_result(task->request.track, ErrorCode::disabled, "Online disabled");
                    for (auto& w : task->waiters) {
                        if (w.active_generation.has_value() && *w.active_generation != current_gen) {
                            continue; // Stale active-track response rejected.
                        }

                        ready_waiters.push_back(std::move(w));
                    }
                }
                task->waiters.clear();
            }

            if (!ready_waiters.empty()) {
                invoke_callbacks(std::move(ready_waiters), result);
            }
        }
    }

    LyricsResult execute_task(const std::shared_ptr<PendingTask>& task) {
        const auto stop = task->stop_source.get_token();
        if (stop.stop_requested()) {
            return make_cancelled_result(task->request.track, ErrorCode::cancelled, "Request cancelled");
        }

        // 1. Run local providers first (never blocked by online toggle or rate limits).
        bool had_local_error = false;
        LyricsResult local_error_res;
        for (const auto& provider : local_providers) {
            if (stop.stop_requested()) {
                return make_cancelled_result(
                    task->request.track, ErrorCode::cancelled, "Request cancelled");
            }
            LyricsResult res = provider->fetch(task->request, stop);
            if (res.status == LyricsStatus::cancelled) {
                return res;
            }
            if (res.has_lyrics() || res.status == LyricsStatus::instrumental ||
                res.status == LyricsStatus::ambiguous) {
                return res;
            }
            if (res.status == LyricsStatus::provider_unavailable && !had_local_error) {
                local_error_res = std::move(res);
                had_local_error = true;
            }
        }

        // 2. Check whether online lookup is allowed and enabled right now.
        if (!task->allow_online || !online_enabled.load(std::memory_order_acquire) ||
            online_providers.empty()) {
            if (had_local_error) {
                return local_error_res;
            }
            LyricsResult miss;
            miss.requested_track = task->request.track;
            miss.status = LyricsStatus::not_found;
            miss.provider = local_providers.empty() ? ProviderKind::none : local_providers.front()->kind();
            miss.provider_name = local_providers.empty() ? std::string{} : std::string{local_providers.front()->name()};
            return miss;
        }

        // 3. Enforce rate-limit backoff before dispatching any online network request.
        {
            std::lock_guard lock(mutex);
            const auto now = clock();
            if (now < rate_limited_until) {
                const auto rem = std::chrono::duration_cast<std::chrono::seconds>(
                    rate_limited_until - now + std::chrono::milliseconds{999});
                LyricsResult throttled;
                throttled.requested_track = task->request.track;
                throttled.status = LyricsStatus::rate_limited;
                throttled.provider = ProviderKind::lrclib;
                throttled.provider_name = "lrclib";
                throttled.error = {
                    ErrorCode::rate_limited,
                    429,
                    rem,
                    "Skipped online request during active rate-limit backoff"
                };
                return throttled;
            }
        }

        // 4. Query online providers.
        LyricsResult last_online;
        last_online.requested_track = task->request.track;
        last_online.status = LyricsStatus::not_found;
        task->running_online.store(true, std::memory_order_release);

        for (const auto& provider : online_providers) {
            if (stop.stop_requested() || !online_enabled.load(std::memory_order_acquire)) {
                return make_cancelled_result(
                    task->request.track,
                    online_enabled.load(std::memory_order_acquire) ? ErrorCode::cancelled : ErrorCode::disabled,
                    "Online lookup cancelled");
            }

            LyricsResult res = provider->fetch(task->request, stop);
            if (res.status == LyricsStatus::cancelled) {
                return res;
            }
            if (res.status == LyricsStatus::rate_limited) {
                std::lock_guard lock(mutex);
                ++consecutive_rate_limits;
                const std::uint32_t shift = std::min<std::uint32_t>(consecutive_rate_limits - 1u, 4u);
                const auto computed = config.default_rate_limit_backoff * (1LL << shift);
                // Only cap locally computed delays. A server deadline is a minimum.
                const auto delay = std::clamp(res.error.retry_after.value_or(
                    std::min(std::chrono::seconds{computed}, config.max_rate_limit_backoff)),
                    std::chrono::seconds{1}, std::chrono::seconds{UINT32_MAX});
                // Spread simultaneous clients over the following second.
                const auto jitter = std::chrono::milliseconds{1 + GetTickCount64() % 999};
                const auto candidate_until = clock() + delay + jitter;
                if (candidate_until > rate_limited_until) {
                    rate_limited_until = candidate_until;
                }
                res.error.retry_after = delay + std::chrono::seconds{1};
                return res;
            }

            if (res.status != LyricsStatus::provider_unavailable) {
                std::lock_guard lock(mutex);
                consecutive_rate_limits = 0;
                if (rate_limited_until <= clock()) rate_limited_until = TimePoint{};
            }

            if (res.has_lyrics() || res.status == LyricsStatus::instrumental ||
                res.status == LyricsStatus::ambiguous) {
                return res;
            }
            last_online = std::move(res);
        }

        return last_online;
    }

    std::optional<LyricsResult> lookup_cached_internal(const LyricsRequest& req, bool online_now) {
        if (online_now) {
            if (auto hit = cache.get(LyricsCache::make_key(req, true), req.track)) {
                return hit;
            }
            if (auto local_hit = cache.get(LyricsCache::make_key(req, false), req.track)) {
                if ((local_hit->provider == ProviderKind::local_file ||
                     local_hit->provider == ProviderKind::local_directory) &&
                    (local_hit->has_lyrics() || local_hit->status == LyricsStatus::instrumental)) {
                    return local_hit;
                }
            }
            return std::nullopt;
        }
        return cache.get(LyricsCache::make_key(req, false), req.track);
    }

    RequestId submit(
        std::shared_ptr<Impl> self,
        const LyricsRequest& req,
        std::optional<std::uint64_t> active_gen,
        LyricsCallback cb) {
        {
            Stops stops;
            std::lock_guard lock(mutex);
            if (shutting_down) return 0;
            if (active_gen) {
                if (*active_gen != active_generation.load()) return 0;
                supersede_active_locked(*active_gen,stops); // also supersede on synchronous hits
            }
        }
        if (req.track.title.empty() && !req.track.explicit_local_file.has_value()) {
            if (cb) {
                cb(make_unavailable_result(
                    req.track,
                    ErrorCode::invalid_request,
                    "Track title or explicit local file is required"));
            }
            return 0;
        }

        const bool online_now = online_enabled.load(std::memory_order_acquire);
        const CacheKey key = LyricsCache::make_key(req, online_now);

        if (auto cached = lookup_cached_internal(req, online_now)) {
            if (!active_gen.has_value() ||
                *active_gen == active_generation.load(std::memory_order_acquire)) {
                if (cb) {
                    cb(std::move(*cached));
                }
            }
            return 0;
        }

        // Fast check when online is disabled and no local providers exist.
        if (!online_now && local_providers.empty()) {
            if (cb) {
                LyricsResult miss;
                miss.status = LyricsStatus::not_found;
                miss.requested_track = req.track;
                miss.error = {ErrorCode::disabled, 0, std::nullopt, "Online retrieval disabled and no local provider configured"};
                cb(std::move(miss));
            }
            return 0;
        }

        std::optional<LyricsResult> sync_error_to_deliver;
        RequestId assigned_id = 0;
        {
            std::lock_guard lock(mutex);
            if (shutting_down) {
                sync_error_to_deliver = make_cancelled_result(
                    req.track, ErrorCode::cancelled, "Lyrics service is shutting down");
            } else {
                // Re-evaluate generation in case active_generation changed concurrently.
                if (active_gen.has_value() &&
                    *active_gen != active_generation.load(std::memory_order_acquire)) {
                    return 0;
                }

                assigned_id = next_request_id++;
                Waiter w{assigned_id, req.track, active_gen, std::move(cb)};

                auto it = in_flight.find(key);
                if (it != in_flight.end() && it->second && !it->second->cancelled) {
                    it->second->waiters.push_back(std::move(w));
                    return assigned_id;
                }

                if (queue.size() >= config.max_pending_requests) {
                    queue.erase(
                        std::remove_if(
                            queue.begin(),
                            queue.end(),
                            [](const std::shared_ptr<PendingTask>& t) {
                                return !t || t->cancelled || t->waiters.empty();
                            }),
                        queue.end());
                }
                if (queue.size() >= config.max_pending_requests) {
                    sync_error_to_deliver = make_unavailable_result(
                        req.track,
                        ErrorCode::rate_limited,
                        "Pending lyrics request queue is full");
                    cb = std::move(w.callback);
                    assigned_id = 0;
                } else {
                    auto task = std::make_shared<PendingTask>();
                    task->key = key;
                    task->request = req;
                    task->allow_online = online_now;
                    task->waiters.push_back(std::move(w));
                    in_flight[key] = task;
                    queue.push_back(task);
                    ensure_worker_locked(std::move(self));
                    cv.notify_one();
                    return assigned_id;
                }
            }
        }

        if (sync_error_to_deliver && cb) {
            cb(std::move(*sync_error_to_deliver));
        }
        return assigned_id;
    }

    void supersede_active_locked(std::uint64_t new_gen,Stops& stops) {
        for (auto it = in_flight.begin(); it != in_flight.end();) {
            auto& task = it->second;
            auto& waiters = task->waiters;
            waiters.erase(
                std::remove_if(
                    waiters.begin(),
                    waiters.end(),
                    [new_gen](const Waiter& w) {
                        return w.active_generation.has_value() && *w.active_generation != new_gen;
                    }),
                waiters.end());
            if (waiters.empty()) {
                task->cancelled = true;
                stops.push_back(task->stop_source);
                it = in_flight.erase(it);
            } else {
                ++it;
            }
        }
    }

    void shutdown() {
        std::vector<std::thread> to_join;
        {
            Stops stops;
            std::lock_guard lock(mutex);
            if (shutting_down && workers.empty()) {
                return;
            }
            shutting_down = true;
            for (auto& [k, task] : in_flight) {
                task->cancelled = true;
                stops.push_back(task->stop_source);
                task->waiters.clear();
            }
            in_flight.clear();
            queue.clear();
            to_join.swap(workers);
        }
        cv.notify_all();
        for (auto& t : to_join) {
            if (t.joinable()) {
                // A callback can release the last public owner. The worker still
                // holds Impl until it returns to its shutdown check.
                if (t.get_id() == std::this_thread::get_id()) t.detach();
                else t.join();
            }
        }
    }
};

LyricsService::LyricsService(
    LyricsServiceConfig config,
    std::vector<std::shared_ptr<ILyricsProvider>> providers,
    ClockFn clock_fn)
    : impl_(std::make_shared<Impl>(
          std::move(config),
          std::move(providers),
          std::move(clock_fn))) {}

LyricsService::~LyricsService() {
    shutdown();
}

void LyricsService::set_online_enabled(bool enabled) {
    const bool prev = impl_->online_enabled.exchange(enabled, std::memory_order_acq_rel);
    if (prev == enabled || enabled) {
        return;
    }

    // Disabling online retrieval: cancel in-flight online requests without publishing stale results.


    std::vector<std::pair<LyricsCallback, TrackIdentity>> cancelled_callbacks;
    {
        Stops stops;
        std::lock_guard lock(impl_->mutex);
        impl_->cache.invalidate_online_entries();
        const bool no_local = impl_->local_providers.empty();
        for (auto it = impl_->in_flight.begin(); it != impl_->in_flight.end();) {
            auto& task = it->second;
            if (task->allow_online && (no_local || task->running_online.load(std::memory_order_acquire))) {
                task->cancelled = true;
                stops.push_back(task->stop_source);
                for (auto& w : task->waiters) {
                    if (w.callback) {
                        cancelled_callbacks.emplace_back(std::move(w.callback), std::move(w.track));
                    }
                }
                task->waiters.clear();
                it = impl_->in_flight.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (auto& [cb, track] : cancelled_callbacks) {
        cb(make_cancelled_result(
            track,
            ErrorCode::disabled,
            "Online lyrics retrieval disabled"));
    }
}

bool LyricsService::is_online_enabled() const noexcept {
    return impl_->online_enabled.load(std::memory_order_acquire);
}

std::optional<LyricsResult> LyricsService::lookup_cached(const LyricsRequest& request) {
    const bool online_now = impl_->online_enabled.load(std::memory_order_acquire);
    return impl_->lookup_cached_internal(request, online_now);
}

RequestId LyricsService::request(const LyricsRequest& request, LyricsCallback callback) {
    return impl_->submit(impl_, request, std::nullopt, std::move(callback));
}

RequestId LyricsService::request_active(const LyricsRequest& request, LyricsCallback callback) {
    const std::uint64_t gen =
        impl_->active_generation.fetch_add(1, std::memory_order_acq_rel) + 1;
    return impl_->submit(impl_, request, gen, std::move(callback));
}

void LyricsService::cancel(RequestId id) {
    if (id == 0) {
        return;
    }
    std::vector<std::pair<LyricsCallback, TrackIdentity>> cancelled_callbacks;
    {
        Stops stops;
        std::lock_guard lock(impl_->mutex);
        for (auto it = impl_->in_flight.begin(); it != impl_->in_flight.end();) {
            auto& task = it->second;
            auto& waiters = task->waiters;
            for (auto wit = waiters.begin(); wit != waiters.end();) {
                if (wit->id == id) {
                    if (wit->callback) {
                        cancelled_callbacks.emplace_back(std::move(wit->callback), std::move(wit->track));
                    }
                    wit = waiters.erase(wit);
                } else {
                    ++wit;
                }
            }
            if (waiters.empty()) {
                task->cancelled = true;
                stops.push_back(task->stop_source);
                it = impl_->in_flight.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& [cb, track] : cancelled_callbacks) {
        cb(make_cancelled_result(track, ErrorCode::cancelled, "Request cancelled"));
    }
}

void LyricsService::cancel_active() {
    Stops stops;
    std::lock_guard lock(impl_->mutex);
    const auto gen=impl_->active_generation.fetch_add(1, std::memory_order_acq_rel)+1;
    impl_->supersede_active_locked(gen,stops);
}

void LyricsService::invalidate_session(std::uint64_t session_id) {
    Stops stops;
    std::lock_guard lock(impl_->mutex);
    for (auto it = impl_->in_flight.begin(); it != impl_->in_flight.end();) {
        auto& task = it->second;
        auto& waiters = task->waiters;
        waiters.erase(
            std::remove_if(
                waiters.begin(),
                waiters.end(),
                [session_id](const Impl::Waiter& w) {
                    return w.track.session_id == session_id;
                }),
            waiters.end());
        if (waiters.empty()) {
            task->cancelled = true;
            stops.push_back(task->stop_source);
            it = impl_->in_flight.erase(it);
        } else {
            ++it;
        }
    }
}

std::uint64_t LyricsService::active_generation() const noexcept {
    return impl_->active_generation.load(std::memory_order_acquire);
}

std::size_t LyricsService::worker_count() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->workers.size();
}

std::optional<std::chrono::seconds> LyricsService::rate_limit_remaining() const {
    std::lock_guard lock(impl_->mutex);
    const auto now = impl_->clock();
    if (now >= impl_->rate_limited_until) {
        return std::nullopt;
    }
    return std::chrono::duration_cast<std::chrono::seconds>(
        impl_->rate_limited_until - now + std::chrono::milliseconds{999});
}

void LyricsService::shutdown() {
    impl_->shutdown();
}

} // namespace wave::lyrics
