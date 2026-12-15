#include "wave/theme/theme_all.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

namespace {
using namespace wave::theme;
using Clock = std::chrono::steady_clock;

std::vector<std::uint8_t> make_synthetic_cover(std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(w) * h * 4u);
    std::mt19937 rng(777);
    std::uniform_int_distribution<int> noise(-12, 12);

    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const float fx = static_cast<float>(x) / static_cast<float>(w);
            const float fy = static_cast<float>(y) / static_cast<float>(h);
            int r = static_cast<int>(30 + 180 * fx);
            int g = static_cast<int>(40 + 140 * fy);
            int b = static_cast<int>(180 - 110 * fx);
            if (fx > 0.35f && fx < 0.65f && fy > 0.35f && fy < 0.65f) {
                r = 240; g = 195; b = 60;
            }
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4u;
            buf[idx + 0] = static_cast<std::uint8_t>(std::clamp(b + noise(rng), 0, 255));
            buf[idx + 1] = static_cast<std::uint8_t>(std::clamp(g + noise(rng), 0, 255));
            buf[idx + 2] = static_cast<std::uint8_t>(std::clamp(r + noise(rng), 0, 255));
            buf[idx + 3] = 255;
        }
    }
    return buf;
}

} // namespace

int main() {
    volatile std::uint64_t sink = 0;

    // 1. 192x192 Waveledge native Cover palette extraction.
    {
        const auto buf = make_synthetic_cover(192, 192);
        const ArtworkView view{buf.data(), buf.size(), 192, 192, 0, PixelFormat::bgra8_premul};
        constexpr int kIter = 2000;
        const auto t0 = Clock::now();
        for (int i = 0; i < kIter; ++i) {
            const auto pal = extract_artwork_palette(view);
            sink += pal.vibrant.to_rgb24();
        }
        const auto dt = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
        std::printf("extract_artwork_palette (192x192 BGRA): %.2f us/extract\n", dt / kIter);
    }

    // 2. 1024x1024 large album art palette extraction.
    {
        const auto buf = make_synthetic_cover(1024, 1024);
        const ArtworkView view{buf.data(), buf.size(), 1024, 1024, 0, PixelFormat::bgra8_premul};
        constexpr int kIter = 500;
        const auto t0 = Clock::now();
        for (int i = 0; i < kIter; ++i) {
            const auto pal = extract_artwork_palette(view);
            sink += pal.vibrant.to_rgb24();
        }
        const auto dt = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
        std::printf("extract_artwork_palette (1024x1024 BGRA): %.2f us/extract\n", dt / kIter);
    }

    // 3. Adaptive theme resolution & contrast enforcement.
    {
        const auto buf = make_synthetic_cover(192, 192);
        const auto pal = extract_artwork_palette({buf.data(), buf.size(), 192, 192});
        ThemeConfig cfg{ThemePreset::adaptive, AdaptiveBaseMode::dark};
        constexpr int kIter = 5000;
        const auto t0 = Clock::now();
        for (int i = 0; i < kIter; ++i) {
            const auto res = apply_adaptive_palette(cfg, pal);
            sink += res.accents.accent.to_rgb24();
        }
        const auto dt = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
        std::printf("apply_adaptive_palette: %.2f us/resolve\n", dt / kIter);
    }

    // 4. Cached render-frame controller lookup.
    {
        const auto buf = make_synthetic_cover(192, 192);
        const ArtworkView view{buf.data(), buf.size(), 192, 192};
        ThemeController ctrl(ThemeConfig{ThemePreset::adaptive, AdaptiveBaseMode::dark});
        ctrl.update_artwork(1, view);
        constexpr int kIter = 200'000;
        const auto t0 = Clock::now();
        for (int i = 0; i < kIter; ++i) {
            ctrl.update_artwork(1, view);
            sink += ctrl.current().accents.accent.to_rgb24();
        }
        const auto dt = std::chrono::duration<double, std::nano>(Clock::now() - t0).count();
        std::printf("ThemeController::update_artwork (cached hit): %.1f ns/call\n", dt / kIter);
    }

    std::printf("sink=%llu\n", static_cast<unsigned long long>(sink));
    return 0;
}
