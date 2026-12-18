#include "wave/lyrics/lrclib_provider.h"
#include "wave/lyrics/parser.h"

#include <windows.h>
#include <objbase.h>
#include <winhttp.h>
#include <roapi.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace wave::lyrics {
namespace {

using winrt::Windows::Data::Json::IJsonValue;
using winrt::Windows::Data::Json::JsonArray;
using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValueType;

std::wstring to_wide(std::string_view utf8) {
    const std::u16string u16 = utf8_to_utf16(utf8);
    return std::wstring(reinterpret_cast<const wchar_t*>(u16.data()), u16.size());
}

std::string from_wide(std::wstring_view wide) {
    return utf16_to_utf8(
        std::u16string_view{reinterpret_cast<const char16_t*>(wide.data()), wide.size()});
}

// Own one balanced initialization on a worker. Respect an existing STA.
struct JsonApartment {
    HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
    ~JsonApartment() { if (SUCCEEDED(result)) RoUninitialize(); }
};

// get_activation_factory<Class, Interface>() uses the projection's static cache.
// Keep this factory strictly inside the caller's apartment lifetime.
template<class Class, class Interface>
Interface json_factory() {
    Interface result{nullptr};
    winrt::hstring name{winrt::name_of<Class>()};
    winrt::check_hresult(RoGetActivationFactory(static_cast<HSTRING>(winrt::get_abi(name)),
        winrt::guid_of<Interface>(),winrt::put_abi(result)));
    return result;
}

struct UniqueEvent {
    HANDLE handle{nullptr};
    UniqueEvent() = default;
    explicit UniqueEvent(bool manual_reset) noexcept
        : handle(CreateEventW(nullptr, manual_reset ? TRUE : FALSE, FALSE, nullptr)) {}
    ~UniqueEvent() {
        if (handle) {
            CloseHandle(handle);
        }
    }
    UniqueEvent(const UniqueEvent&) = delete;
    UniqueEvent& operator=(const UniqueEvent&) = delete;
};

struct WinHttpHandle {
    HINTERNET handle{nullptr};
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET h) noexcept : handle(h) {}
    ~WinHttpHandle() { reset(); }
    void reset() noexcept {
        if (handle) {
            WinHttpCloseHandle(handle);
            handle = nullptr;
        }
    }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
};

struct AsyncHttpContext {
    // WinHTTP can still write after cancellation until HANDLE_CLOSING.
    std::vector<char> read_buffer = std::vector<char>(16384);
    UniqueEvent step_event{false};
    UniqueEvent cancel_event{true};
    UniqueEvent closed_event{true};
    std::atomic<bool> failed{false};
    std::atomic<DWORD> winhttp_error{0};
    std::atomic<DWORD> secure_flags{0};
    std::atomic<DWORD> bytes_available{0};
    std::atomic<DWORD> bytes_read{0};

    [[nodiscard]] bool valid() const noexcept {
        return step_event.handle != nullptr &&
               cancel_event.handle != nullptr &&
               closed_event.handle != nullptr;
    }

    static void CALLBACK callback(
        HINTERNET,
        DWORD_PTR dwContext,
        DWORD dwInternetStatus,
        LPVOID lpvStatusInformation,
        DWORD dwStatusInformationLength) noexcept {
        if (!dwContext) {
            return;
        }
        auto* holder = reinterpret_cast<std::shared_ptr<AsyncHttpContext>*>(dwContext);
        if (dwInternetStatus == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
            std::shared_ptr<AsyncHttpContext> ctx = std::move(*holder);
            delete holder;
            if (ctx && ctx->closed_event.handle) {
                SetEvent(ctx->closed_event.handle);
            }
            return;
        }

        const auto ctx = *holder;
        if (!ctx) {
            return;
        }
        switch (dwInternetStatus) {
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            SetEvent(ctx->step_event.handle);
            break;
        case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
            if (lpvStatusInformation && dwStatusInformationLength >= sizeof(DWORD)) {
                ctx->bytes_available.store(*static_cast<const DWORD*>(lpvStatusInformation),
                                           std::memory_order_release);
            }
            SetEvent(ctx->step_event.handle);
            break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            ctx->bytes_read.store(dwStatusInformationLength, std::memory_order_release);
            SetEvent(ctx->step_event.handle);
            break;
        case WINHTTP_CALLBACK_STATUS_SECURE_FAILURE:
            if (lpvStatusInformation && dwStatusInformationLength >= sizeof(DWORD)) {
                ctx->secure_flags.store(*static_cast<const DWORD*>(lpvStatusInformation),
                                        std::memory_order_release);
            }
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: {
            DWORD err = ERROR_WINHTTP_OPERATION_CANCELLED;
            if (lpvStatusInformation && dwStatusInformationLength >= sizeof(WINHTTP_ASYNC_RESULT)) {
                err = static_cast<const WINHTTP_ASYNC_RESULT*>(lpvStatusInformation)->dwError;
            }
            ctx->winhttp_error.store(err, std::memory_order_release);
            ctx->failed.store(true, std::memory_order_release);
            SetEvent(ctx->step_event.handle);
            break;
        }
        default:
            break;
        }
    }
};

enum class WaitOutcome {
    completed,
    cancelled,
    timed_out,
    wait_failed
};

WaitOutcome wait_step(
    const AsyncHttpContext& ctx,
    std::chrono::steady_clock::time_point deadline) noexcept {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return WaitOutcome::timed_out;
    }
    const auto rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    const DWORD timeout_ms = rem_ms > static_cast<long long>(std::numeric_limits<DWORD>::max() - 1)
                                 ? (std::numeric_limits<DWORD>::max() - 1)
                                 : static_cast<DWORD>(std::max<long long>(1, rem_ms));
    HANDLE handles[2] = {ctx.cancel_event.handle, ctx.step_event.handle};
    const DWORD wait_res = WaitForMultipleObjects(2, handles, FALSE, timeout_ms);
    if (wait_res == WAIT_OBJECT_0) {
        return WaitOutcome::cancelled;
    }
    if (wait_res == WAIT_OBJECT_0 + 1) {
        return WaitOutcome::completed;
    }
    if (wait_res == WAIT_TIMEOUT) {
        return WaitOutcome::timed_out;
    }
    return WaitOutcome::wait_failed;
}

ErrorCode classify_winhttp_error(DWORD err, DWORD secure_flags) noexcept {
    if (secure_flags != 0) {
        return ErrorCode::tls_error;
    }
    switch (err) {
    case ERROR_WINHTTP_OPERATION_CANCELLED:
        return ErrorCode::cancelled;
    case ERROR_WINHTTP_TIMEOUT:
        return ErrorCode::timeout;
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_INVALID_CA:
    case ERROR_WINHTTP_SECURE_CERT_REV_FAILED:
    case ERROR_WINHTTP_SECURE_CERT_REVOKED:
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED:
        return ErrorCode::tls_error;
    default:
        return ErrorCode::network_unavailable;
    }
}

std::optional<std::chrono::seconds> parse_retry_after_header(HINTERNET hRequest) {
    DWORD size = 0;
    WinHttpQueryHeaders(
        hRequest,
        WINHTTP_QUERY_RETRY_AFTER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        nullptr,
        &size,
        WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0 || size > 512) {
        return std::nullopt;
    }
    std::wstring buf(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(
            hRequest,
            WINHTTP_QUERY_RETRY_AFTER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            buf.data(),
            &size,
            WINHTTP_NO_HEADER_INDEX)) {
        return std::nullopt;
    }
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    const std::string s = from_wide(buf);
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) {
        ++i;
    }
    if (i >= s.size() || !std::isdigit(static_cast<unsigned char>(s[i]))) {
        return std::nullopt;
    }
    std::uint64_t secs = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
        secs = std::min<std::uint64_t>(UINT32_MAX, secs * 10u + static_cast<std::uint64_t>(s[i] - '0'));
        ++i;
    }
    return std::chrono::seconds{static_cast<long long>(secs)};
}

std::optional<std::uint64_t> query_content_length(HINTERNET hRequest) {
    DWORD size = 0;
    WinHttpQueryHeaders(
        hRequest,
        WINHTTP_QUERY_CONTENT_LENGTH,
        WINHTTP_HEADER_NAME_BY_INDEX,
        nullptr,
        &size,
        WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0 || size > 256) {
        return std::nullopt;
    }
    std::wstring buf(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(
            hRequest,
            WINHTTP_QUERY_CONTENT_LENGTH,
            WINHTTP_HEADER_NAME_BY_INDEX,
            buf.data(),
            &size,
            WINHTTP_NO_HEADER_INDEX)) {
        return std::nullopt;
    }
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    const std::string s = from_wide(buf);
    if (s.empty()) {
        return std::nullopt;
    }
    std::uint64_t val = 0;
    for (char c : s) {
        if (c == ' ' || c == '\t') {
            continue;
        }
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return std::nullopt;
        }
        const auto d = static_cast<std::uint64_t>(c - '0');
        if (val > (std::numeric_limits<std::uint64_t>::max() - d) / 10u) {
            return std::numeric_limits<std::uint64_t>::max();
        }
        val = val * 10u + d;
    }
    return val;
}

// --- Windows.Data.Json helpers ---

std::optional<std::string> try_get_string(const JsonObject& obj, const wchar_t* key) {
    const winrt::hstring hkey(key);
    if (!obj.HasKey(hkey)) {
        return std::nullopt;
    }
    const IJsonValue val = obj.Lookup(hkey);
    if (!val || val.ValueType() != JsonValueType::String) {
        return std::nullopt;
    }
    const winrt::hstring hstr = val.GetString();
    return utf16_to_utf8(
        std::u16string_view{reinterpret_cast<const char16_t*>(hstr.data()), hstr.size()});
}

std::optional<double> try_get_number(const JsonObject& obj, const wchar_t* key) {
    const winrt::hstring hkey(key);
    if (!obj.HasKey(hkey)) {
        return std::nullopt;
    }
    const IJsonValue val = obj.Lookup(hkey);
    if (!val || val.ValueType() != JsonValueType::Number) {
        return std::nullopt;
    }
    return val.GetNumber();
}

std::optional<bool> try_get_bool(const JsonObject& obj, const wchar_t* key) {
    const winrt::hstring hkey(key);
    if (!obj.HasKey(hkey)) {
        return std::nullopt;
    }
    const IJsonValue val = obj.Lookup(hkey);
    if (!val || val.ValueType() != JsonValueType::Boolean) {
        return std::nullopt;
    }
    return val.GetBoolean();
}

struct LrcLibRecord {
    std::int64_t id{};
    std::string track_name;
    std::string artist_name;
    std::string album_name;
    std::optional<Timestamp> duration;
    bool instrumental{};
    bool has_word_sync{};
    std::string plain_lyrics;
    std::string synced_lyrics;
    std::string lyricsfile;
};

bool parse_lrclib_record(const JsonObject& obj, LrcLibRecord& out) {
    const auto id_num = try_get_number(obj, L"id");
    const auto track_name = try_get_string(obj, L"trackName");
    const auto alt_name = try_get_string(obj, L"name");
    const auto artist_name = try_get_string(obj, L"artistName");

    if (!id_num && !track_name && !alt_name) {
        return false;
    }
    if (id_num && *id_num>0 && *id_num<9e18) {
        out.id = static_cast<std::int64_t>(std::llround(*id_num));
    }
    out.track_name = track_name.value_or(alt_name.value_or(""));
    out.artist_name = artist_name.value_or("");
    out.album_name = try_get_string(obj, L"albumName").value_or("");
    if (const auto dur_sec = try_get_number(obj, L"duration")) {
        if (std::isfinite(*dur_sec) && *dur_sec > 0.0) {
            out.duration = try_seconds_to_timestamp(*dur_sec);
        }
    }
    out.instrumental = try_get_bool(obj, L"instrumental").value_or(false);
    out.has_word_sync = try_get_bool(obj, L"hasWordSync").value_or(false);
    out.plain_lyrics = try_get_string(obj, L"plainLyrics").value_or("");
    out.synced_lyrics = try_get_string(obj, L"syncedLyrics").value_or("");
    out.lyricsfile = try_get_string(obj, L"lyricsfile").value_or("");
    return !out.track_name.empty();
}

std::string compute_content_fingerprint(const LrcLibRecord& rec) {
    if (rec.instrumental) {
        return "instrumental";
    }
    std::string_view src = !rec.synced_lyrics.empty()
                               ? std::string_view{rec.synced_lyrics}
                               : std::string_view{rec.plain_lyrics};
    if (src.empty()) {
        return {};
    }
    // FNV-1a 64-bit over normalized non-timestamp characters for cheap duplicate vs conflict detection.
    std::uint64_t hash = 14695981039346656037ULL;
    bool in_bracket = false;
    for (unsigned char c : src) {
        if (c == '[' || c == '<') {
            in_bracket = true;
            continue;
        }
        if (in_bracket) {
            if (c == ']' || c == '>') {
                in_bracket = false;
            }
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            continue;
        }
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<unsigned char>(c - 'A' + 'a');
        }
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    char hex[17]{};
    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) {
        hex[i] = kHex[hash & 0xFu];
        hash >>= 4u;
    }
    return std::string(hex, 16);
}

TrackCandidate to_candidate(const LrcLibRecord& rec) {
    TrackCandidate c;
    c.id = std::to_string(rec.id);
    c.title = rec.track_name;
    c.artist = rec.artist_name;
    c.album = rec.album_name;
    c.duration = rec.duration;
    c.instrumental = rec.instrumental;
    c.has_word_sync = rec.has_word_sync && !rec.lyricsfile.empty();
    c.has_synced = !rec.synced_lyrics.empty();
    c.has_plain = !rec.plain_lyrics.empty();
    c.content_fingerprint = compute_content_fingerprint(rec);
    return c;
}

void backfill_metadata(LyricsMetadata& meta, const LrcLibRecord& rec) {
    if (meta.title.empty()) meta.title = rec.track_name;
    if (meta.artist.empty()) meta.artist = rec.artist_name;
    if (meta.album.empty()) meta.album = rec.album_name;
    if (!meta.parsed_length && rec.duration) meta.parsed_length = rec.duration;
}

LyricsResult materialize_record(
    const LrcLibRecord& rec,
    const LyricsRequest& request,
    const LrcLibConfig& config,
    MatchDiagnostics match_diag) {
    LyricsResult out;
    out.requested_track = request.track;
    out.provider = ProviderKind::lrclib;
    out.provider_name = "lrclib";
    out.source_id = rec.id > 0 ? std::to_string(rec.id) : std::string{};
    out.match = std::move(match_diag);

    if (rec.instrumental) {
        LyricsDocument doc;
        doc.kind = SyncKind::empty;
        backfill_metadata(doc.metadata, rec);
        out.status = LyricsStatus::instrumental;
        out.document = std::make_shared<const LyricsDocument>(std::move(doc));
        return out;
    }

    if (rec.has_word_sync && !rec.lyricsfile.empty()) {
        if (auto word_doc = try_parse_lyricsfile_yaml(rec.lyricsfile, config.parse_options)) {
            backfill_metadata(word_doc->metadata, rec);
            out.status = LyricsStatus::synced;
            out.document = std::make_shared<const LyricsDocument>(std::move(*word_doc));
            return out;
        }
    }

    if (!rec.synced_lyrics.empty()) {
        ParseResult parsed = parse_lrc(rec.synced_lyrics, config.parse_options);
        out.parse_diagnostics = std::move(parsed.diagnostics);
        if (parsed.document.is_synced()) {
            backfill_metadata(parsed.document.metadata, rec);
            out.status = LyricsStatus::synced;
            out.document = std::make_shared<const LyricsDocument>(std::move(parsed.document));
            return out;
        }
        if (request.allow_plain_fallback && !parsed.document.empty()) {
            backfill_metadata(parsed.document.metadata, rec);
            out.status = LyricsStatus::plain;
            out.document = std::make_shared<const LyricsDocument>(std::move(parsed.document));
            return out;
        }
    }

    if (request.allow_plain_fallback && !rec.plain_lyrics.empty()) {
        ParseResult parsed = parse_plain(rec.plain_lyrics, config.parse_options);
        out.parse_diagnostics = std::move(parsed.diagnostics);
        if (!parsed.document.empty()) {
            backfill_metadata(parsed.document.metadata, rec);
            out.status = LyricsStatus::plain;
            out.document = std::make_shared<const LyricsDocument>(std::move(parsed.document));
            return out;
        }
    }

    out.status = LyricsStatus::not_found;
    out.match.summary = "LRCLIB record contained no usable lyrics for current fallback settings";
    return out;
}

// --- Minimal bounded YAML v1.0 parser for LRCLIB lyricsfile ---

std::string_view trim_yaml_space(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool decode_yaml_scalar(std::string_view raw, std::string& out) {
    raw = trim_yaml_space(raw);
    if (raw.empty() || raw == "null" || raw == "~") {
        out.clear();
        return true;
    }
    if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
        out.clear();
        out.reserve(raw.size() - 2);
        for (std::size_t i = 1; i + 1 < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 2 < raw.size()) {
                const char esc = raw[++i];
                switch (esc) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case '\\': out.push_back('\\'); break;
                case '"': out.push_back('"'); break;
                case '/': out.push_back('/'); break;
                default: out.push_back(esc); break;
                }
            } else {
                out.push_back(raw[i]);
            }
        }
        out = sanitize_utf8(out);
        return true;
    }
    if (raw.size() >= 2 && raw.front() == '\'' && raw.back() == '\'') {
        out.clear();
        out.reserve(raw.size() - 2);
        for (std::size_t i = 1; i + 1 < raw.size(); ++i) {
            if (raw[i] == '\'' && i + 2 < raw.size() && raw[i + 1] == '\'') {
                out.push_back('\'');
                ++i;
            } else {
                out.push_back(raw[i]);
            }
        }
        out = sanitize_utf8(out);
        return true;
    }
    out = sanitize_utf8(raw);
    return true;
}

std::optional<Timestamp> parse_ms_scalar(std::string_view raw, Timestamp max_ts) noexcept {
    raw = trim_yaml_space(raw);
    if (raw.empty()) {
        return std::nullopt;
    }
    std::uint64_t v = 0;
    const std::uint64_t cap = max_ts.count() > 0 ? static_cast<std::uint64_t>(max_ts.count()) : 0u;
    for (char c : raw) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return std::nullopt;
        }
        const auto d = static_cast<std::uint64_t>(c - '0');
        if (d > cap || v > (cap - d) / 10u) {
            return std::nullopt;
        }
        v = v * 10u + d;
    }
    return Timestamp{static_cast<Timestamp::rep>(v)};
}

} // namespace

std::string url_encode(std::string_view utf8) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(utf8.size());
    for (unsigned char c : utf8) {
        const bool unreserved =
            (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4u) & 0xFu]);
            out.push_back(kHex[c & 0xFu]);
        }
    }
    return out;
}

std::optional<LyricsDocument> try_parse_lyricsfile_yaml(
    std::string_view yaml,
    const ParseOptions& options) {
    if (yaml.empty() || yaml.size() > options.limits.max_input_bytes) {
        return std::nullopt;
    }

    struct RawWord {
        std::string text;
        std::optional<Timestamp> start;
        std::optional<Timestamp> end;
    };
    struct RawLine {
        std::string text;
        bool has_text{};
        std::optional<Timestamp> start;
        std::optional<Timestamp> end;
        std::vector<RawWord> words;
    };

    enum class Section { root, metadata, lines, words };
    Section section = Section::root;
    std::size_t lines_indent = 0;
    std::size_t words_indent = 0;
    std::vector<RawLine> raw_lines;
    LyricsMetadata meta;

    auto next_line = [&](std::size_t& pos) -> std::string_view {
        const std::size_t nl = yaml.find('\n', pos);
        if (nl == std::string_view::npos) {
            auto s = yaml.substr(pos);
            pos = yaml.size();
            return s;
        }
        auto s = yaml.substr(pos, nl - pos);
        pos = nl + 1;
        return s;
    };

    std::size_t pos = 0;
    std::size_t total_words = 0;
    while (pos < yaml.size()) {
        std::string_view line = next_line(pos);
        if (line.size() > options.limits.max_line_bytes) return std::nullopt;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        std::size_t indent = 0;
        while (indent < line.size() && line[indent] == ' ') {
            ++indent;
        }
        const std::string_view stripped = trim_yaml_space(line);
        if (stripped.empty() || stripped.front() == '#') {
            continue;
        }

        // Top-level sections reset cleanly at indent 0.
        if (indent == 0 && !stripped.starts_with("- ")) {
            if (stripped.starts_with("version:")) {
                std::string version;
                decode_yaml_scalar(stripped.substr(8),version);
                if (version!="1.0") return std::nullopt;
            }
            if (stripped == "metadata:") {
                section = Section::metadata;
                continue;
            }
            if (stripped == "lines:") {
                section = Section::lines;
                lines_indent = 0;
                continue;
            }
            if (stripped == "plain:" || stripped == "plain: |" || stripped == "plain: |-") {
                section = Section::root;
                continue;
            }
            section = Section::root;
            continue;
        }

        if (section == Section::metadata) {
            const std::size_t colon = stripped.find(':');
            if (colon != std::string_view::npos) {
                const auto k = trim_yaml_space(stripped.substr(0, colon));
                const auto v = stripped.substr(colon + 1);
                std::string val;
                decode_yaml_scalar(v, val);
                if (k == "title") meta.title = std::move(val);
                else if (k == "artist") meta.artist = std::move(val);
                else if (k == "album") meta.album = std::move(val);
                else if (k == "language") meta.language = std::move(val);
                else if (k == "duration_ms") {
                    meta.parsed_length = parse_ms_scalar(v, options.limits.max_timestamp);
                }
            }
            continue;
        }

        if (section == Section::lines || section == Section::words) {
            if (section == Section::words && indent <= lines_indent && stripped.starts_with("- ")) {
                section = Section::lines;
            }
            if (section == Section::words && indent < words_indent && !stripped.starts_with("- ")) {
                section = Section::lines;
            }

            if (section == Section::lines && stripped.starts_with("- ")) {
                if (raw_lines.size() >= options.limits.max_lines) {
                    return std::nullopt;
                }
                lines_indent = indent;
                raw_lines.emplace_back();
                const std::string_view rest = trim_yaml_space(stripped.substr(2));
                const std::size_t colon = rest.find(':');
                if (colon != std::string_view::npos) {
                    const auto k = trim_yaml_space(rest.substr(0, colon));
                    const auto v = rest.substr(colon + 1);
                    if (k == "text") {
                        decode_yaml_scalar(v, raw_lines.back().text);
                        raw_lines.back().has_text = true;
                    } else if (k == "start_ms") {
                        raw_lines.back().start = parse_ms_scalar(v, options.limits.max_timestamp);
                    } else if (k == "end_ms") {
                        raw_lines.back().end = parse_ms_scalar(v, options.limits.max_timestamp);
                    }
                }
                continue;
            }

            if (section == Section::lines && !raw_lines.empty()) {
                if (stripped == "words:") {
                    section = Section::words;
                    words_indent = indent + 1;
                    continue;
                }
                const std::size_t colon = stripped.find(':');
                if (colon != std::string_view::npos) {
                    const auto k = trim_yaml_space(stripped.substr(0, colon));
                    const auto v = stripped.substr(colon + 1);
                    if (k == "text") {
                        decode_yaml_scalar(v, raw_lines.back().text);
                        raw_lines.back().has_text = true;
                    } else if (k == "start_ms") {
                        raw_lines.back().start = parse_ms_scalar(v, options.limits.max_timestamp);
                    } else if (k == "end_ms") {
                        raw_lines.back().end = parse_ms_scalar(v, options.limits.max_timestamp);
                    }
                }
                continue;
            }

            if (section == Section::words && !raw_lines.empty()) {
                auto& words = raw_lines.back().words;
                if (stripped.starts_with("- ")) {
                    if (words.size() >= options.limits.max_words_per_line ||
                        total_words >= options.limits.max_total_words) {
                        return std::nullopt;
                    }
                    words_indent = indent;
                    words.emplace_back();
                    ++total_words;
                    const std::string_view rest = trim_yaml_space(stripped.substr(2));
                    const std::size_t colon = rest.find(':');
                    if (colon != std::string_view::npos) {
                        const auto k = trim_yaml_space(rest.substr(0, colon));
                        const auto v = rest.substr(colon + 1);
                        if (k == "text") decode_yaml_scalar(v, words.back().text);
                        else if (k == "start_ms") words.back().start = parse_ms_scalar(v, options.limits.max_timestamp);
                        else if (k == "end_ms") words.back().end = parse_ms_scalar(v, options.limits.max_timestamp);
                    }
                    continue;
                }
                if (!words.empty()) {
                    const std::size_t colon = stripped.find(':');
                    if (colon != std::string_view::npos) {
                        const auto k = trim_yaml_space(stripped.substr(0, colon));
                        const auto v = stripped.substr(colon + 1);
                        if (k == "text") decode_yaml_scalar(v, words.back().text);
                        else if (k == "start_ms") words.back().start = parse_ms_scalar(v, options.limits.max_timestamp);
                        else if (k == "end_ms") words.back().end = parse_ms_scalar(v, options.limits.max_timestamp);
                    }
                }
            }
        }
    }

    if (raw_lines.empty()) {
        return std::nullopt;
    }

    LyricsDocument doc;
    doc.metadata = std::move(meta);
    bool any_words = false;
    std::uint32_t line_idx = 0;

    for (auto& rl : raw_lines) {
        ++line_idx;
        if (!rl.start.has_value()) {
            return std::nullopt;
        }
        LyricLine line;
        line.start = *rl.start;
        if (rl.end && *rl.end >= line.start) {
            line.explicit_end = *rl.end;
        }
        line.source_line = line_idx;

        if (!rl.has_text && !rl.words.empty()) {
            for (const auto& rw : rl.words) {
                rl.text.append(rw.text);
            }
        }
        if (rl.text.size() > options.limits.max_line_bytes ||
            (rl.end && *rl.end <= line.start)) return std::nullopt;
        line.text = rl.text;

        if (!rl.words.empty()) {
            std::size_t search_pos = 0;
            for (const auto& rw : rl.words) {
                if (!rw.start || *rw.start < line.start ||
                    (rl.end && *rw.start >= *rl.end) ||
                    (rw.end && (*rw.end <= *rw.start || (rl.end && *rw.end > *rl.end)))) {
                    // Unsupported relative times or invalid word bounds must
                    // not discard a valid absolute line or shift its timestamps.
                    line.words.clear();
                    break;
                }
                if (rw.text.empty()) {
                    continue;
                }
                const std::size_t found = line.text.find(rw.text, search_pos);
                if (found == std::string::npos) {
                    line.words.clear();
                    break;
                }
                std::size_t w_start = found;
                std::size_t w_end = found + rw.text.size();
                search_pos = w_end;
                while (w_start < w_end && (line.text[w_start] == ' ' || line.text[w_start] == '\t')) {
                    ++w_start;
                }
                while (w_end > w_start && (line.text[w_end - 1] == ' ' || line.text[w_end - 1] == '\t')) {
                    --w_end;
                }
                if (w_end > w_start) {
                    std::optional<Timestamp> w_explicit_end;
                    if (rw.end && *rw.end >= *rw.start) {
                        w_explicit_end = *rw.end;
                    }
                    line.words.push_back(LyricWord{
                        *rw.start,
                        w_explicit_end,
                        static_cast<std::uint32_t>(w_start),
                        static_cast<std::uint32_t>(w_end - w_start)
                    });
                }
            }
            if (!line.words.empty()) {
                std::stable_sort(
                    line.words.begin(),
                    line.words.end(),
                    [](const LyricWord& a, const LyricWord& b) noexcept {
                        return a.start < b.start;
                    });
                any_words = true;
            }
        }

        doc.lines.push_back(std::move(line));
    }

    std::stable_sort(
        doc.lines.begin(),
        doc.lines.end(),
        [](const LyricLine& a, const LyricLine& b) noexcept {
            return a.start < b.start;
        });

    doc.kind = any_words ? SyncKind::word_synced : SyncKind::line_synced;
    if (options.detect_intro_instrumental && !doc.lines.empty() &&
        doc.lines.front().start >= options.intro_instrumental_threshold) {
        doc.instrumental_intervals.push_back(InstrumentalInterval{
            Timestamp{0},
            doc.lines.front().start,
            InstrumentalKind::intro,
            std::nullopt
        });
    }
    return doc;
}

// --- WinHttpTransport ---

WinHttpTransport::WinHttpTransport(WinHttpConfig config)
    : config_(std::move(config)) {}

WinHttpTransport::~WinHttpTransport() {
    close();
}

void WinHttpTransport::close() {
    std::lock_guard lock(session_mutex_);
    session_.reset();
}

bool WinHttpTransport::ensure_session(std::string& out_error) {
    std::lock_guard lock(session_mutex_);
    if (session_) {
        return true;
    }
    const std::wstring ua = to_wide(
        config_.user_agent.empty() ? std::string_view{"Waveledge/2.1.0"} : std::string_view{config_.user_agent});
    HINTERNET h = WinHttpOpen(
        ua.c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        WINHTTP_FLAG_ASYNC);
    if (!h) {
        out_error = "WinHttpOpen failed with error " + std::to_string(GetLastError());
        return false;
    }

    // Enforce TLS 1.2+ (and TLS 1.3 where supported by Windows).
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(h, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    session_=std::shared_ptr<void>(h,[](void* handle){ WinHttpCloseHandle(handle); });
    return true;
}

HttpResponse WinHttpTransport::get(const HttpRequest& request, std::stop_token stop) {
    HttpResponse resp;
    if (stop.stop_requested()) {
        resp.transport_error = ErrorCode::cancelled;
        resp.error_message = "HTTP request cancelled before dispatch";
        return resp;
    }

    std::string err_msg;
    if (!ensure_session(err_msg)) {
        resp.transport_error = ErrorCode::network_unavailable;
        resp.error_message = std::move(err_msg);
        return resp;
    }

    std::shared_ptr<void> session;
    {
        std::lock_guard lock(session_mutex_);
        session = session_;
    }
    if (!session) {
        resp.transport_error = ErrorCode::network_unavailable;
        resp.error_message = "WinHTTP session unavailable";
        return resp;
    }

    const std::wstring wurl = to_wide(request.url);
    URL_COMPONENTS comps{};
    comps.dwStructSize = sizeof(comps);
    comps.dwSchemeLength = static_cast<DWORD>(-1);
    comps.dwHostNameLength = static_cast<DWORD>(-1);
    comps.dwUrlPathLength = static_cast<DWORD>(-1);
    comps.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &comps) ||
        comps.dwHostNameLength == 0) {
        resp.transport_error = ErrorCode::invalid_request;
        resp.error_message = "Invalid HTTP request URL";
        return resp;
    }

    if (comps.nScheme != INTERNET_SCHEME_HTTPS && !config_.allow_insecure_http_for_tests) {
        resp.transport_error = ErrorCode::tls_error;
        resp.error_message = "Only HTTPS URLs are permitted";
        return resp;
    }

    const std::wstring host(comps.lpszHostName, comps.dwHostNameLength);
    std::wstring path_and_query;
    if (comps.dwUrlPathLength > 0) {
        path_and_query.assign(comps.lpszUrlPath, comps.dwUrlPathLength);
    } else {
        path_and_query = L"/";
    }
    if (comps.dwExtraInfoLength > 0) {
        path_and_query.append(comps.lpszExtraInfo, comps.dwExtraInfoLength);
    }

    const WinHttpHandle hConnect(WinHttpConnect(session.get(), host.c_str(), comps.nPort, 0));
    if (!hConnect.handle) {
        resp.transport_error = ErrorCode::network_unavailable;
        resp.error_message = "WinHttpConnect failed";
        return resp;
    }

    const DWORD open_flags =
        (comps.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET raw_req = WinHttpOpenRequest(
        hConnect.handle,
        L"GET",
        path_and_query.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        open_flags);
    if (!raw_req) {
        resp.transport_error = ErrorCode::network_unavailable;
        resp.error_message = "WinHttpOpenRequest failed";
        return resp;
    }

    const int timeout_ms = static_cast<int>(
        std::clamp<long long>(request.timeout.count(), 100, 60'000));
    WinHttpSetTimeouts(raw_req, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

    WinHttpHandle pending(raw_req);
    auto ctx = std::make_shared<AsyncHttpContext>();
    if (!ctx->valid()) {
        resp.transport_error = ErrorCode::network_unavailable;
        resp.error_message = "Failed to allocate WinHTTP synchronization events";
        return resp;
    }

    auto* ctx_holder = new std::shared_ptr<AsyncHttpContext>(ctx);
    DWORD_PTR raw_ctx = reinterpret_cast<DWORD_PTR>(ctx_holder);
    if (!WinHttpSetOption(raw_req, WINHTTP_OPTION_CONTEXT_VALUE, &raw_ctx, sizeof(raw_ctx)) ||
        WinHttpSetStatusCallback(
            raw_req,
            &AsyncHttpContext::callback,
            WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES,
            0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        delete ctx_holder;
        resp.transport_error = ErrorCode::network_unavailable;
        resp.error_message = "Failed to configure WinHTTP async callback";
        return resp;
    }

    // Worker owns raw_req solely; HANDLE_CLOSING releases ctx_holder and signals closed_event.
    struct AsyncRequestCloseGuard {
        HINTERNET& req;
        std::shared_ptr<AsyncHttpContext> ctx_ref;
        ~AsyncRequestCloseGuard() {
            if (req) {
                WinHttpCloseHandle(req);
                req = nullptr;
                WaitForSingleObject(ctx_ref->closed_event.handle, 5000);
            }
        }
    } req_guard{raw_req, ctx};
    pending.handle = nullptr;

    std::stop_callback stop_cb(stop, [ctx]() noexcept {
        SetEvent(ctx->cancel_event.handle);
    });

    if (stop.stop_requested()) {
        resp.transport_error = ErrorCode::cancelled;
        resp.error_message = "HTTP request cancelled";
        return resp;
    }

    std::wstring extra_headers;
    for (const auto& [hk, hv] : request.headers) {
        extra_headers.append(to_wide(hk));
        extra_headers.append(L": ");
        extra_headers.append(to_wide(hv));
        extra_headers.append(L"\r\n");
    }

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds{timeout_ms};

    auto handle_wait_failure = [&](WaitOutcome wo) -> bool {
        if (wo == WaitOutcome::completed) {
            if (ctx->failed.load(std::memory_order_acquire)) {
                const DWORD err = ctx->winhttp_error.load(std::memory_order_acquire);
                const DWORD sec = ctx->secure_flags.load(std::memory_order_acquire);
                resp.transport_error = classify_winhttp_error(err, sec);
                resp.error_message = "WinHTTP async failure code " + std::to_string(err);
                return false;
            }
            return true;
        }
        if (wo == WaitOutcome::cancelled) {
            resp.transport_error = ErrorCode::cancelled;
            resp.error_message = "HTTP request cancelled";
        } else if (wo == WaitOutcome::timed_out) {
            resp.transport_error = ErrorCode::timeout;
            resp.error_message = "HTTP request timed out";
        } else {
            resp.transport_error = ErrorCode::network_unavailable;
            resp.error_message = "WinHTTP wait failed";
        }
        return false;
    };

    if (!WinHttpSendRequest(
            raw_req,
            extra_headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : extra_headers.c_str(),
            extra_headers.empty() ? 0 : static_cast<DWORD>(extra_headers.size()),
            WINHTTP_NO_REQUEST_DATA,
            0,
            0,
            raw_ctx)) {
        const DWORD err = GetLastError();
        resp.transport_error = classify_winhttp_error(err, ctx->secure_flags.load());
        resp.error_message = "WinHttpSendRequest failed with error " + std::to_string(err);
        return resp;
    }
    if (!handle_wait_failure(wait_step(*ctx, deadline))) {
        return resp;
    }

    if (!WinHttpReceiveResponse(raw_req, nullptr)) {
        const DWORD err = GetLastError();
        resp.transport_error = classify_winhttp_error(err, ctx->secure_flags.load());
        resp.error_message = "WinHttpReceiveResponse failed with error " + std::to_string(err);
        return resp;
    }
    if (!handle_wait_failure(wait_step(*ctx, deadline))) {
        return resp;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    if (!WinHttpQueryHeaders(
            raw_req,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status_code,
            &status_size,
            WINHTTP_NO_HEADER_INDEX)) {
        resp.transport_error = ErrorCode::malformed_response;
        resp.error_message = "Missing HTTP status code";
        return resp;
    }
    resp.status_code = static_cast<int>(status_code);
    resp.retry_after = parse_retry_after_header(raw_req);

    if (const auto content_length = query_content_length(raw_req)) {
        if (*content_length > request.max_response_bytes) {
            resp.transport_error = ErrorCode::response_too_large;
            resp.error_message = "HTTP Content-Length exceeds maximum response limit";
            return resp;
        }
        resp.body.reserve(static_cast<std::size_t>(*content_length));
    }

    auto& chunk = ctx->read_buffer;
    for (;;) {
        ctx->bytes_available.store(0, std::memory_order_release);
        if (!WinHttpQueryDataAvailable(raw_req, nullptr)) {
            const DWORD err = GetLastError();
            resp.transport_error = classify_winhttp_error(err, ctx->secure_flags.load());
            resp.error_message = "WinHttpQueryDataAvailable failed";
            return resp;
        }
        if (!handle_wait_failure(wait_step(*ctx, deadline))) {
            return resp;
        }
        const DWORD avail = ctx->bytes_available.load(std::memory_order_acquire);
        if (avail == 0) {
            break;
        }
        if (avail > request.max_response_bytes - resp.body.size()) {
            resp.transport_error = ErrorCode::response_too_large;
            resp.error_message = "HTTP response body exceeded max_response_bytes";
            return resp;
        }
        const std::size_t to_read = std::min<std::size_t>(avail, chunk.size());

        ctx->bytes_read.store(0, std::memory_order_release);
        if (!WinHttpReadData(raw_req, chunk.data(), static_cast<DWORD>(to_read), nullptr)) {
            const DWORD err = GetLastError();
            resp.transport_error = classify_winhttp_error(err, ctx->secure_flags.load());
            resp.error_message = "WinHttpReadData failed";
            return resp;
        }
        if (!handle_wait_failure(wait_step(*ctx, deadline))) {
            return resp;
        }
        const DWORD got = ctx->bytes_read.load(std::memory_order_acquire);
        if (got == 0) {
            break;
        }
        if (resp.body.size() + got > request.max_response_bytes) {
            resp.transport_error = ErrorCode::response_too_large;
            resp.error_message = "HTTP response body exceeded max_response_bytes";
            return resp;
        }
        resp.body.append(chunk.data(), got);
    }

    return resp;
}

// --- LrcLibProvider ---

LrcLibProvider::LrcLibProvider(
    LrcLibConfig config,
    std::shared_ptr<IHttpTransport> transport)
    : config_(std::move(config)),
      transport_(transport ? std::move(transport)
                           : std::make_shared<WinHttpTransport>(
                                 WinHttpConfig{config_.user_agent, false})) {
    while (!config_.base_url.empty() && config_.base_url.back() == '/') {
        config_.base_url.pop_back();
    }
}

std::string LrcLibProvider::build_get_url(const TrackIdentity& track) const {
    std::string url = config_.base_url + "/api/get?track_name=" + url_encode(track.title) +
                      "&artist_name=" + url_encode(track.artist);
    if (!track.album.empty()) {
        url += "&album_name=" + url_encode(track.album);
    }
    if (track.duration) {
        const long long secs = track.duration->count() / 1000 + (track.duration->count() % 1000 >= 500);
        if (secs >= 1 && secs <= 3600) {
            url += "&duration=" + std::to_string(secs);
        }
    }
    return url;
}

std::string LrcLibProvider::build_search_url(const TrackIdentity& track) const {
    std::string url = config_.base_url + "/api/search?track_name=" + url_encode(track.title);
    if (!track.artist.empty()) {
        url += "&artist_name=" + url_encode(track.artist);
    }
    return url;
}

HttpResponse LrcLibProvider::send_get(
    const std::string& url,
    std::chrono::milliseconds timeout,
    std::stop_token stop) const {
    HttpRequest req;
    req.url = url;
    req.timeout = timeout;
    req.max_response_bytes = config_.max_response_bytes;
    const std::string ua =
        config_.user_agent.empty() ? std::string{"Waveledge/2.1.0"} : config_.user_agent;
    req.headers = {
        {"User-Agent", ua},
        {"Accept", "application/json"}
    };
    return transport_->get(req, stop);
}

LyricsResult LrcLibProvider::fetch(const LyricsRequest& request, std::stop_token stop) try {
    LyricsResult out;
    out.requested_track = request.track;
    out.provider = ProviderKind::lrclib;
    out.provider_name = std::string{name()};

    if (stop.stop_requested()) {
        out.status = LyricsStatus::cancelled;
        out.error = {ErrorCode::cancelled, 0, std::nullopt, "Request cancelled"};
        return out;
    }

    if (request.track.title.empty() || request.track.artist.empty()) {
        out.status = LyricsStatus::not_found;
        out.error = {ErrorCode::invalid_request, 0, std::nullopt, "Both title and artist are required for LRCLIB"};
        return out;
    }

    MatchOptions match_opts = config_.match_options;
    match_opts.allow_plain_fallback = request.allow_plain_fallback;

    auto map_http_failure = [&](const HttpResponse& http) -> LyricsResult {
        LyricsResult err_res = out;
        if (http.transport_error == ErrorCode::cancelled || stop.stop_requested()) {
            err_res.status = LyricsStatus::cancelled;
            err_res.error = {ErrorCode::cancelled, http.status_code, std::nullopt, "Request cancelled"};
            return err_res;
        }
        if (http.transport_error != ErrorCode::none) {
            err_res.status = LyricsStatus::provider_unavailable;
            err_res.error = {http.transport_error, http.status_code, http.retry_after, http.error_message};
            return err_res;
        }
        if (http.status_code == 429 || (http.status_code == 503 && http.retry_after)) {
            err_res.status = LyricsStatus::rate_limited;
            err_res.error = {
                ErrorCode::rate_limited,
                http.status_code,
                http.retry_after.value_or(std::chrono::seconds{30}),
                "LRCLIB requested a pause (HTTP " + std::to_string(http.status_code) + ")"
            };
            return err_res;
        }
        err_res.status = LyricsStatus::provider_unavailable;
        err_res.error = {
            ErrorCode::http_error,
            http.status_code,
            http.retry_after,
            "Unexpected HTTP status " + std::to_string(http.status_code)
        };
        return err_res;
    };

    JsonApartment apartment;
    if (FAILED(apartment.result) && apartment.result != RPC_E_CHANGED_MODE) {
        out.status = LyricsStatus::provider_unavailable;
        out.error.code = ErrorCode::malformed_response;
        return out;
    }

    // 1. Exact/signature lookup: GET /api/get
    const HttpResponse get_resp = send_get(build_get_url(request.track), request.timeout, stop);
    if (get_resp.transport_error != ErrorCode::none) {
        return map_http_failure(get_resp);
    }
    if (get_resp.status_code == 429 ||
        (get_resp.status_code != 200 && get_resp.status_code != 404)) {
        return map_http_failure(get_resp);
    }

    if (get_resp.status_code == 200) {
        if (get_resp.body.size() > config_.max_response_bytes) {
            out.status = LyricsStatus::provider_unavailable;
            out.error = {ErrorCode::response_too_large, 200, std::nullopt, "Response exceeded max_response_bytes"};
            return out;
        }
        JsonObject obj{nullptr};
        const std::wstring wbody = to_wide(get_resp.body);
        if (!json_factory<JsonObject, winrt::Windows::Data::Json::IJsonObjectStatics>().TryParse(winrt::hstring(wbody), obj) || !obj) {
            out.status = LyricsStatus::provider_unavailable;
            out.error = {ErrorCode::malformed_response, 200, std::nullopt, "Malformed JSON from /api/get"};
            return out;
        }

        LrcLibRecord rec;
        if (!parse_lrclib_record(obj, rec)) {
            out.status = LyricsStatus::provider_unavailable;
            out.error = {ErrorCode::malformed_response, 200, std::nullopt, "Missing required fields in /api/get JSON"};
            return out;
        }

        const auto cand = to_candidate(rec);
        const auto sel = select_best_candidate(request.track, {cand}, match_opts);
        if (sel.selected_index.has_value()) {
            return materialize_record(rec, request, config_, sel.diagnostics);
        }
        // /api/get returned a record that our conservative matcher rejected; fall through to /api/search if allowed.
        if (!request.allow_search_fallback) {
            out.status = LyricsStatus::not_found;
            out.match = sel.diagnostics;
            return out;
        }
    } else if (!request.allow_search_fallback) {
        out.status = LyricsStatus::not_found;
        out.match.summary = "No exact match on LRCLIB /api/get";
        return out;
    }

    if (stop.stop_requested()) {
        out.status = LyricsStatus::cancelled;
        out.error = {ErrorCode::cancelled, 0, std::nullopt, "Request cancelled before fallback search"};
        return out;
    }

    // 2. Conservative fallback search: GET /api/search
    const HttpResponse search_resp = send_get(build_search_url(request.track), request.timeout, stop);
    if (search_resp.transport_error != ErrorCode::none) {
        return map_http_failure(search_resp);
    }
    if (search_resp.status_code == 404) {
        out.status = LyricsStatus::not_found;
        return out;
    }
    if (search_resp.status_code != 200) {
        return map_http_failure(search_resp);
    }
    if (search_resp.body.size() > config_.max_response_bytes) {
        out.status = LyricsStatus::provider_unavailable;
        out.error = {ErrorCode::response_too_large, 200, std::nullopt, "Search response exceeded max_response_bytes"};
        return out;
    }

    JsonArray arr{nullptr};
    const std::wstring wsearch = to_wide(search_resp.body);
    if (!json_factory<JsonArray, winrt::Windows::Data::Json::IJsonArrayStatics>().TryParse(winrt::hstring(wsearch), arr) || !arr) {
        out.status = LyricsStatus::provider_unavailable;
        out.error = {ErrorCode::malformed_response, 200, std::nullopt, "Malformed JSON array from /api/search"};
        return out;
    }

    std::vector<LrcLibRecord> records;
    std::vector<TrackCandidate> candidates;
    const std::uint32_t count = std::min<std::uint32_t>(
        arr.Size(),
        static_cast<std::uint32_t>(config_.max_search_candidates));
    records.reserve(count);
    candidates.reserve(count);

    for (std::uint32_t i = 0; i < count; ++i) {
        const IJsonValue elem = arr.GetAt(i);
        if (!elem || elem.ValueType() != JsonValueType::Object) {
            continue;
        }
        LrcLibRecord rec;
        if (parse_lrclib_record(elem.GetObject(), rec)) {
            candidates.push_back(to_candidate(rec));
            records.push_back(std::move(rec));
        }
    }

    const auto sel = select_best_candidate(request.track, candidates, match_opts);
    if (sel.ambiguous) {
        out.status = LyricsStatus::ambiguous;
        out.match = sel.diagnostics;
        return out;
    }
    if (!sel.selected_index.has_value()) {
        out.status = LyricsStatus::not_found;
        out.match = sel.diagnostics;
        return out;
    }

    return materialize_record(records[*sel.selected_index], request, config_, sel.diagnostics);
}
catch (winrt::hresult_error const&) {
    LyricsResult error;
    error.requested_track=request.track;
    error.provider=ProviderKind::lrclib;
    error.status=LyricsStatus::provider_unavailable;
    error.error.code=ErrorCode::malformed_response;
    return error;
}
} // namespace wave::lyrics
