#pragma once

#include "wave/lyrics/matching.h"
#include "wave/lyrics/provider.h"

#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace wave::lyrics {

struct HttpRequest {
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::chrono::milliseconds timeout{5000};
    std::size_t max_response_bytes{1024u * 1024u};
};

struct HttpResponse {
    ErrorCode transport_error{ErrorCode::none};
    int status_code{0};
    std::string body;
    std::optional<std::chrono::seconds> retry_after;
    std::string error_message;
};

/// Minimal HTTP GET abstraction enabling native WinHTTP production transport and deterministic mock tests.
class IHttpTransport {
public:
    virtual ~IHttpTransport() = default;

    [[nodiscard]] virtual HttpResponse get(
        const HttpRequest& request,
        std::stop_token stop) = 0;
};

struct WinHttpConfig {
    std::string user_agent = "Waveledge/2.1.0 (https://github.com/acoent/waveledge)";
    bool allow_insecure_http_for_tests = false;
};

/// Native Windows WinHTTP transport with lazy session initialization, HTTPS cert validation,
/// response size caps, deadlines, Retry-After parsing, and lock-free stop_token wakeup.
class WinHttpTransport final : public IHttpTransport {
public:
    explicit WinHttpTransport(WinHttpConfig config = {});
    ~WinHttpTransport() override;

    WinHttpTransport(const WinHttpTransport&) = delete;
    WinHttpTransport& operator=(const WinHttpTransport&) = delete;

    [[nodiscard]] HttpResponse get(
        const HttpRequest& request,
        std::stop_token stop) override;

    void close();

private:
    WinHttpConfig config_;
    std::mutex session_mutex_;
    std::shared_ptr<void> session_; // Each active request retains the parent session across close().

    [[nodiscard]] bool ensure_session(std::string& out_error);
};

struct LrcLibConfig {
    std::string base_url = "https://lrclib.net";
    std::string user_agent = "Waveledge/2.1.0 (https://github.com/acoent/waveledge)";
    std::size_t max_response_bytes = 1024u * 1024u;
    std::size_t max_search_candidates = 20u;
    MatchOptions match_options{};
    ParseOptions parse_options{};
};

/// LRCLIB provider implementing GET /api/get and conservative GET /api/search fallback.
class LrcLibProvider final : public ILyricsProvider {
public:
    explicit LrcLibProvider(
        LrcLibConfig config = {},
        std::shared_ptr<IHttpTransport> transport = nullptr);

    [[nodiscard]] std::string_view name() const noexcept override { return "lrclib"; }
    [[nodiscard]] ProviderKind kind() const noexcept override { return ProviderKind::lrclib; }
    [[nodiscard]] bool is_online() const noexcept override { return true; }

    [[nodiscard]] const LrcLibConfig& config() const noexcept { return config_; }

    [[nodiscard]] LyricsResult fetch(
        const LyricsRequest& request,
        std::stop_token stop) override;

    /// Builds RFC 3986 percent-encoded query URLs for /api/get and /api/search (exposed for diagnostics/tests).
    [[nodiscard]] std::string build_get_url(const TrackIdentity& track) const;
    [[nodiscard]] std::string build_search_url(const TrackIdentity& track) const;

private:
    LrcLibConfig config_;
    std::shared_ptr<IHttpTransport> transport_;

    [[nodiscard]] HttpResponse send_get(
        const std::string& url,
        std::chrono::milliseconds timeout,
        std::stop_token stop) const;
};

/// RFC 3986 percent-encoding of UTF-8 query parameters.
[[nodiscard]] std::string url_encode(std::string_view utf8);

/// Parses LRCLIB's optional YAML v1.0 `lyricsfile` word-sync format into a LyricsDocument.
/// Returns std::nullopt if the payload is empty, unsupported, or contains invalid structure.
[[nodiscard]] std::optional<LyricsDocument> try_parse_lyricsfile_yaml(
    std::string_view yaml,
    const ParseOptions& options = {});

} // namespace wave::lyrics
