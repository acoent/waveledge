#pragma once
#include "render.h"
#include "settings.h"
#include "visuals.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>
#include <winrt/base.h>

namespace wave {

enum class SettingsCategory : int {
    General = 0,
    Appearance = 1,
    Lyrics = 2,
    Floating = 3,
    Typography = 4,
    Animations = 5,
    Count = 6
};

enum class SettingsAction {
    None = 0,
    ToggleCloseToTray,
    ToggleInlineLyrics,
    ToggleImmersive,
    ToggleFloatingLyrics,
    ToggleLyricsEnabled,
    ToggleOnlineLyrics,
    ChooseLyricsFolder,
    ClearLyricsFolder,
    OffsetEarlier,
    OffsetReset,
    OffsetLater,
    PresetDark,
    PresetLight,
    PresetOled,
    PresetAdaptive,
    ChooseAccent,
    ClearAccent,
    SetPlayerOpacity,
    BgSolid,
    BgStaticGradient,
    BgAmbientFlow,
    SetBgIntensity,
    SetBgMotion,
    ToggleLyricGlow,
    SetGlowIntensity,
    Opacity100,
    Opacity85,
    Opacity70,
    ToggleEditOverlay,
    RestoreOverlay,
    ToggleOverlayLock,
    ToggleOverlayTop,
    ToggleOverlayPass,
    SetOverlayBackdrop,
    OverlayNarrower,
    OverlayWider,
    OverlayShorter,
    OverlayTaller,
    FontSegoe,
    FontGeorgia,
    FontCalibri,
    SetFontSize,
    ToggleFitToWindow,
    SpacingTighter,
    SpacingLooser,
    AlignLeft,
    AlignCenter,
    AlignRight,
    ToggleContextLines,
    MotionOff,
    MotionSubtle,
    MotionStandard,
    MotionExpressive,
    ToggleReduceMotion,
    ResetToDefaults
};

struct SettingsOption {
    std::wstring text;
    SettingsAction action{SettingsAction::None};
    bool selected{};
    bool enabled{true};
    D2D1_RECT_F rect{};
};

struct SettingsRow {
    enum class Kind { Toggle, Segment, Stepper, DualStepper, SliderNumeric, Buttons, Info };
    Kind kind{Kind::Info};
    std::wstring label;
    std::wstring description;
    std::wstring valueText;
    std::wstring secondaryValueText;
    std::wstring unitSuffix;
    int sliderValue{};
    int sliderMin{};
    int sliderMax{};
    bool checked{};
    bool enabled{true};
    bool hasSwatch{};
    uint32_t swatchRgb{};
    SettingsAction toggleAction{SettingsAction::None};
    std::vector<SettingsOption> options;
    D2D1_RECT_F rowRect{};
};

class SettingsWindow {
public:
    static constexpr int windowWidth = 600;
    static constexpr int windowHeight = 508;

    struct Callbacks {
        std::function<void(SettingsAction, int)> onAction;
        std::function<void()> onClosed;
    };

    SettingsWindow() = default;
    SettingsWindow(SettingsWindow const&) = delete;
    ~SettingsWindow();

    void open(HICON icon, Settings const& settings, Visuals const& visuals, int offsetMs, bool overlayEditing,
              SettingsCategory initial = SettingsCategory::General, Callbacks callbacks = {}, HWND player = nullptr);
    static void stack(HWND dialog, HWND player, bool active);
    void keepAbovePlayer();
    void close();
    void refresh(Settings const& settings, Visuals const& visuals, int offsetMs, bool overlayEditing);
    bool isVisible() const noexcept;
    HWND handle() const noexcept { return hwnd_; }
    SettingsCategory category() const noexcept { return category_; }
    void setCategory(SettingsCategory c);

    // Keyboard, numeric input & layout helpers exposed for deterministic testing.
    enum class FocusZone { Sidebar, Row, ResetButton, Close, Confirm };
    FocusZone focusZone() const noexcept { return focusZone_; }
    int focusRow() const noexcept { return focusRow_; }
    int focusSub() const noexcept { return focusSub_; }
    bool isEditingNumeric() const noexcept { return numericRow_ >= 0; }
    std::wstring const& numericBuffer() const noexcept { return numericText_; }
    bool isConfirmingReset() const noexcept { return confirmingReset_; }
    int confirmFocus() const noexcept { return confirmFocus_; }

    bool handleKey(UINT vk, bool shift, Settings const& settings, int offsetMs, bool overlayEditing,
                   std::function<void(SettingsAction, int)> const& dispatch);
    static std::optional<int> parseNumericInput(std::wstring_view text, int minVal, int maxVal);
    static std::vector<SettingsRow> layoutCategory(SettingsCategory category, Settings const& settings,
                                                   int offsetMs, bool overlayEditing, int maxFontDip = 0);
    static bool drawOffscreen(IWICBitmap** outBitmap, UINT dpi, SettingsCategory category,
                              Settings const& settings, Visuals const& visuals,
                              int offsetMs, bool overlayEditing,
                              FocusZone focusZone = FocusZone::Sidebar, int focusRow = 0, int focusSub = 0,
                              int numericEditRow = -1, std::wstring_view numericText = L"",
                              bool confirmingReset = false, int confirmFocus = 0);

private:
    HWND hwnd_{}, player_{};
    HICON icon_{};
    Settings snapshot_{};
    Visuals visuals_{};
    int offsetMs_{};
    bool overlayEditing_{};
    SettingsCategory category_{SettingsCategory::General};
    Callbacks callbacks_{};

    FocusZone focusZone_{FocusZone::Sidebar};
    int focusRow_{};
    int focusSub_{};
    int hoverSidebar_{-1};
    int hoverRow_{-1};
    int hoverSub_{-1};
    bool hoverClose_{};
    bool hoverReset_{};
    bool confirmingReset_{};
    int confirmFocus_{}; // 0 = Cancel, 1 = Reset defaults
    int hoverConfirm_{-1}; // -1 = none, 0 = Cancel, 1 = Reset defaults

    int dragSliderRow_{-1};
    int numericRow_{-1};
    std::wstring numericText_;
    bool numericReplace_{};

    winrt::com_ptr<ID2D1Factory> factory_;
    winrt::com_ptr<IDWriteFactory> writeFactory_;
    winrt::com_ptr<ID2D1HwndRenderTarget> target_;

    void ensureFactories();
    void ensureTarget();
    void paint();
    void dispatchAction(SettingsAction action, int value = 0);
    void clampFocus();
    int effectiveMaxFont() const;
    void applySliderAt(int rowIdx, float dipX);
    void beginNumericEdit(int rowIdx);
    void commitNumericEdit(bool cancel);
    bool hitTestPoint(float dipX, float dipY, int& outSidebar, int& outRow, int& outSub, bool& outClose) const;
    static LRESULT CALLBACK route(HWND, UINT, WPARAM, LPARAM) noexcept;
};

} // namespace wave
