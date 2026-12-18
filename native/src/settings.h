#pragma once
#include <filesystem>
#include <string>

namespace wave {
struct LyricsOptions {
    bool enabled{}, online{};
    std::filesystem::path directory;
    bool operator==(LyricsOptions const&) const = default;
};
// Geometry uses screen pixels for the anchor and DIPs for dimensions.
// Integer percentages and enum indices keep the on-disk format locale independent.
struct Appearance {
    int floating{}, top=1, pass=1, locked=1, inlineLyrics=1, context=1, fitToWindow{};
    int left=80, topY=80, w=680, h=186;
    int preset{}, accent=-1, family{}, lyricSize=30, alignment=1, spacing=10;
    int backdrop=88, playerOpacity=100, motion=2, reduced{};
    int bgStyle=1, bgIntensity=55, bgMotion=50, lyricGlow=1, glowIntensity=45;
    int fullLyrics{};
    int immersive{}, immersiveX=-1, immersiveY=-1, immersiveW=540, immersiveH=390;
    bool operator==(Appearance const&) const = default;
};
struct Settings {
    int x=24, y=24;
    bool closeToTray=true;
    LyricsOptions lyrics;
    Appearance look;
    bool operator==(Settings const&) const = default;
};
enum class Load { missing, valid, corrupt, recovered, protectedFile };
struct Config {
    Settings values;
    Load status=Load::missing;
};
std::string serialize(Settings settings);
Config parse(std::string_view text);
std::filesystem::path settingsPath() noexcept;
Config loadSettings(std::filesystem::path const& path) noexcept;
bool saveSettings(std::filesystem::path const& path,Settings settings) noexcept;
// Before 2.1, Motion: Off also held the Ambient background still. Ambient has its
// own control now, so people who had Off selected keep a still background. Runs
// once, recorded in a file beside the settings: the settings format is unchanged
// and stays readable by 2.0.
void adoptIndependentAmbientMotion(std::filesystem::path const& path,Config& config) noexcept;
}
