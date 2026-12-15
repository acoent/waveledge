#pragma once

#include "wave/lyrics/provider.h"

#include <cstddef>
#include <filesystem>
#include <optional>

namespace wave::lyrics {

struct LocalProviderConfig {
    /// Optional explicit directory searched non-recursively using deterministic filenames.
    std::optional<std::filesystem::path> lyrics_directory;
    std::size_t max_file_bytes = 2u * 1024u * 1024u;
    bool allow_plain_txt_fallback = false;
    bool verify_embedded_artist_on_title_only = true;
    ParseOptions parse_options{};
};

/// Reads user-selected local LRC files and performs deterministic lookup in an explicit directory.
class LocalLyricsProvider final : public ILyricsProvider {
public:
    explicit LocalLyricsProvider(LocalProviderConfig config = {});

    [[nodiscard]] std::string_view name() const noexcept override { return "local"; }
    [[nodiscard]] ProviderKind kind() const noexcept override {
        return config_.lyrics_directory.has_value() ? ProviderKind::local_directory
                                                    : ProviderKind::local_file;
    }
    [[nodiscard]] bool is_online() const noexcept override { return false; }

    void set_config(LocalProviderConfig config) { config_ = std::move(config); }
    [[nodiscard]] const LocalProviderConfig& config() const noexcept { return config_; }

    [[nodiscard]] LyricsResult fetch(
        const LyricsRequest& request,
        std::stop_token stop) override;

private:
    LocalProviderConfig config_;

    [[nodiscard]] LyricsResult load_specific_file(
        const std::filesystem::path& path,
        const LyricsRequest& request,
        ProviderKind source_kind,
        bool check_embedded_artist,
        std::stop_token stop) const;
};

/// Sanitizes a UTF-8 metadata component into a safe single Windows filename segment.
[[nodiscard]] std::string sanitize_filename_component(std::string_view utf8);

} // namespace wave::lyrics
