#pragma once
#include "model.h"
#include "lyrics_panel.h"
#include "settings.h"
#include <wave/theme/theme_all.h>
#include <cmath>
#include <vector>

namespace wave {
enum class Ease { linear, smooth, out, glide };
inline float ease(float t,Ease curve) {
    t=std::clamp(t,0.f,1.f);
    if (curve==Ease::smooth) return t*t*(3-2*t);
    if (curve==Ease::out) return 1-(1-t)*(1-t)*(1-t);
    if (curve==Ease::glide) { float u=1-t; return 1-u*u*u*u*u; }
    return t;
}
inline float mix(float a,float b,float t) { return std::lerp(a,b,t); }
inline theme::Color mix(theme::Color a,theme::Color b,float t) { return theme::blend_linear(a,b,t); }
template<class T> struct Tween {
    T from{},to{};
    Time start{};
    unsigned ms{};
    Ease curve=Ease::smooth;
    float fraction(Time now) const {
        return ms?ease(std::chrono::duration<float,std::milli>(now-start).count()/ms,curve):1;
    }
    T at(Time now) const {return active(now)?mix(from,to,fraction(now)):to;}
    bool active(Time now) const {return ms && now<start+std::chrono::milliseconds(ms);}
    void aim(T target,Time now,unsigned duration) {
        from=at(now); to=target; start=now; ms=from==to?0:duration;
    }
    void finish() {ms=0;}
};

inline bool floating(Settings const& s) {return s.lyrics.enabled && s.look.floating;}
inline bool inlinePanel(Settings const& s) {return s.lyrics.enabled && s.look.inlineLyrics;}
inline bool immersiveMode(Settings const& s) noexcept {return s.look.immersive!=0;}
inline bool needsLyrics(Settings const& s,bool playerVisible) {
    return s.lyrics.enabled && (s.look.floating || (playerVisible && (s.look.inlineLyrics || immersiveMode(s))));
}
inline bool hasAmbientAnimation(Appearance const& a) noexcept {
    // Independent of the interface motion profile. Reduce motion stops both.
    return a.bgStyle==2 && !a.reduced && a.bgIntensity>0 && a.bgMotion>0;
}
inline bool hasActiveGlow(Appearance const& a) noexcept {
    return a.lyricGlow!=0 && a.glowIntensity>0;
}
struct AmbientPalette {
    theme::Color primary{};
    theme::Color secondary{};
    theme::Color tertiary{};
    bool hasArtwork{};
    bool operator==(AmbientPalette const&) const = default;
};
inline theme::ThemeConfig themeConfig(Appearance const& a) {
    theme::ThemeConfig cfg;
    cfg.preset=theme::ThemePreset(a.preset);
    if (a.accent>=0) cfg.custom_accent=theme::Color::from_rgb24(a.accent);
    cfg.motion={theme::MotionIntensity(a.motion),bool(a.reduced)};
    cfg.opacity.overlay_opacity=std::max(.25f,a.backdrop/100.f);
    cfg.opacity.window_opacity=a.playerOpacity/100.f;
    cfg.font_family=a.family==1?"Georgia":a.family==2?"Calibri":"Segoe UI";
    theme::TypographyScale type;
    type.headline.size_dip=15.5f;
    type.body.size_dip=12.5f;
    type.caption.size_dip=11.0f;
    type.lyric_overlay.size_dip=float(a.lyricSize);
    type.lyric_context.size_dip=std::clamp(float(a.lyricSize)*.58f,11.f,24.f);
    type.lyric_active.size_dip=std::max(14.5f,float(a.lyricSize)*.72f);
    for (auto* style:{&type.headline,&type.body,&type.caption,&type.lyric_active,&type.lyric_context,&type.lyric_overlay})
        style->font_family=cfg.font_family;
    cfg.custom_typography=type;
    return cfg;
}

struct LyricMotion {
    LyricsPanel old,current;
    Tween<float> reveal{1,1};
    uint64_t session{},track{};
    bool change(LyricsPanel const& p,State const& s,Time now,unsigned ms,Ease curve=Ease::smooth) {
        bool replaced=session!=s.session || track!=s.track;
        session=s.session; track=s.track;
        if (!ms) reveal.finish();
        if (!replaced && p==current) return false;
        if (replaced || current.current!=p.current || current.activeRow!=p.activeRow) {
            old=replaced?LyricsPanel{}:current;
            bool animate=!replaced && !old.current.empty() && !p.current.empty() &&
                old.label==p.label && !old.message && !p.message;
            reveal={0,1,now,animate?ms:0,curve};
        }
        current=p;
        return true;
    }
};

class Visuals {
    theme::ResolvedTheme prior;
    Tween<float> fade{1,1};
    AmbientPalette ambFrom{}, ambTo{};
    Tween<float> ambFade{1,1};
    std::shared_ptr<const Cover> last;
    std::vector<uint8_t> cachedAmbientArt;
    std::optional<theme::ExtractedPalette> localPalette;
    uint64_t serial{};
    uint64_t ambientExtractions{};
    double phaseAccum{};
    Time phaseAnchor{};
    bool configured{};
    // 1 while music plays, 0 while it is paused, eased between the two so the
    // background coasts to rest and picks up again without a jolt.
    float gateFrom{1}, gateTo{1};
    Time gateStart{};
    static constexpr double gateSeconds=1.8;
    // Every frequency in the Ambient field is a multiple of 0.001, so wrapping here is seamless.
    static constexpr double phasePeriod=6.283185307179586*1000;

    static float motionRate(Appearance const& a) noexcept {
        if (!hasAmbientAnimation(a)) return 0.f;
        return 0.155f * (0.25f + 0.75f * (float(a.bgMotion) / 100.f));
    }
    double gateIntegral(Time t) const noexcept {
        double x=std::chrono::duration<double>(t-gateStart).count();
        if (x<=0) return gateFrom*x;
        double s=std::min(1.0,x/gateSeconds);
        double inside=gateFrom*s*gateSeconds+(gateTo-gateFrom)*gateSeconds*(s*s*s-.5*s*s*s*s);
        return inside+gateTo*std::max(0.0,x-gateSeconds);
    }
    float gateAt(Time t) const noexcept {
        double s=std::clamp(std::chrono::duration<double>(t-gateStart).count()/gateSeconds,0.0,1.0);
        return float(gateFrom+(gateTo-gateFrom)*s*s*(3-2*s));
    }
    double travelled(Time now) const noexcept {
        return now>phaseAnchor ? double(motionRate(look))*(gateIntegral(now)-gateIntegral(phaseAnchor)) : 0.0;
    }

    static AmbientPalette buildAmbient(
        theme::ResolvedTheme const& base,
        std::optional<theme::ExtractedPalette> const& pal) {
        // Grade once per target palette. Interpolate the graded colors so a
        // changing hue or a neutral swatch cannot flip halfway through a fade.
        auto grade=[&](theme::Color first,theme::Color second,theme::Color third,bool art) {
            auto polar=[](theme::Color c){return theme::oklab_to_oklch(theme::srgb_to_oklab(c));};
            auto hue=polar(first);
            if (hue.C<.035f) hue=polar(base.accents.accent);
            auto shade=[&](theme::Color c,float offset,float l,float chroma) {
                auto src=polar(c);
                float h=src.C<.035f? hue.h+offset : src.h;
                if (offset && std::cos(h-hue.h)>.66f) h=hue.h+offset;
                return theme::oklch_to_srgb_gamut({base.is_dark?l:1.f-(l-.20f)*.55f,
                    base.is_dark?chroma:chroma*.72f,h});
            };
            return AmbientPalette{shade(first,0,.495f,.165f),shade(second,-1.45f,.455f,.164f),
                                  shade(third,.68f,.555f,.162f),art};
        };
        if (pal && pal->has_usable_colors()) {
            auto c1 = pal->vibrant.a > 0 ? pal->vibrant : pal->dominant;
            auto c2 = pal->muted.a > 0 ? pal->muted : pal->dominant;
            auto c3 = pal->swatches.size() > 2 ? pal->swatches[2].color
                : (base.is_dark ? pal->dark_surface : pal->light_surface);
            if (c3 == c1) c3 = mix(c1, base.accents.accent, 0.5f);
            return grade(c1,c2,c3,true);
        }
        auto fallback1 = base.accents.accent;
        auto fallback2 = mix(base.surfaces.surface, base.accents.accent, 0.45f);
        auto fallback3 = mix(base.surfaces.border, base.accents.accent, 0.35f);
        return grade(fallback1,fallback2,fallback3,false);
    }

public:
    theme::ThemeController controller;
    LyricMotion lines;
    Appearance look;
    theme::ResolvedTheme sample(Time now) const {
        auto result=controller.current();
        if (!fade.active(now)) return result;
        auto u=fade.at(now);
        auto blend=[&](theme::Color& c,theme::Color a){c=mix(a,c,u);};
        blend(result.surfaces.background,prior.surfaces.background);
        blend(result.surfaces.surface,prior.surfaces.surface);
        blend(result.surfaces.border,prior.surfaces.border);
        blend(result.accents.accent,prior.accents.accent);
        blend(result.accents.on_accent,prior.accents.on_accent);
        blend(result.lyrics.overlay_text,prior.lyrics.overlay_text);
        blend(result.lyrics.overlay_text_secondary,prior.lyrics.overlay_text_secondary);
        blend(result.lyrics.active_line,prior.lyrics.active_line);
        blend(result.lyrics.previous_line,prior.lyrics.previous_line);
        blend(result.lyrics.upcoming_line,prior.lyrics.upcoming_line);
        blend(result.lyrics.active_word,prior.lyrics.active_word);
        blend(result.lyrics.overlay_surface,prior.lyrics.overlay_surface);
        blend(result.lyrics.progress_fill,prior.lyrics.progress_fill);
        blend(result.lyrics.progress_track,prior.lyrics.progress_track);
        blend(result.text.primary,prior.text.primary);
        blend(result.text.secondary,prior.text.secondary);
        blend(result.text.muted,prior.text.muted);
        return result;
    }
    AmbientPalette ambientColors(Time now) const {
        if (!ambFade.active(now)) return ambTo;
        auto u=ambFade.at(now);
        return {
            mix(ambFrom.primary,ambTo.primary,u),
            mix(ambFrom.secondary,ambTo.secondary,u),
            mix(ambFrom.tertiary,ambTo.tertiary,u),
            ambTo.hasArtwork || ambFrom.hasArtwork
        };
    }
    float ambientAngle(Time now) const noexcept {
        if (!configured) return 0.f;
        return float(std::fmod(phaseAccum + travelled(now), phasePeriod));
    }
    void setPlaying(bool playing,Time now) noexcept {
        float target=playing?1.f:0.f;
        if (target==gateTo) return;
        if (configured && now>phaseAnchor) {
            phaseAccum=std::fmod(phaseAccum+travelled(now),phasePeriod);
            phaseAnchor=now;
        }
        gateFrom=gateAt(now); gateTo=target; gateStart=now;
    }
    // Whether the background needs frames: enabled, and playing or still coasting.
    bool ambientMoving(Time now) const noexcept {
        return hasAmbientAnimation(look) &&
            (gateTo>0 || now<gateStart+std::chrono::milliseconds(int(gateSeconds*1000)));
    }
    uint64_t ambientExtractionCount() const noexcept { return ambientExtractions; }
    bool transitioning(Time now) const {return fade.active(now) || ambFade.active(now);}
    bool update(Appearance const& a,std::shared_ptr<const Cover> const& art,Time now) {
        if (configured && now > phaseAnchor) {
            phaseAccum = std::fmod(phaseAccum + travelled(now), phasePeriod);
            phaseAnchor = now;
        } else if (!configured) {
            phaseAnchor = now;
        }

        bool config=!configured || look!=a;
        bool adaptive=theme::ThemePreset(a.preset)==theme::ThemePreset::adaptive;
        bool wantPalette=adaptive || a.bgStyle>0;
        bool changed=false;
        if (!wantPalette) {
            last.reset();
            cachedAmbientArt.clear();
            localPalette.reset();
        } else if (art!=last || (adaptive != (theme::ThemePreset(look.preset)==theme::ThemePreset::adaptive)) ||
                   (look.bgStyle==0 && a.bgStyle>0)) {
            // Avoid re-extracting when watchdog sends identical BGRA cover bytes.
            bool artChanged = !last || !art || last->bgra!=art->bgra;
            last=art;
            if (artChanged) {
                ++serial;
                if (!art) {
                    cachedAmbientArt.clear();
                    localPalette.reset();
                }
            }
            changed = artChanged;
        }
        if (!changed && !config) return false;

        auto previousTheme=sample(now);
        auto previousAmbient=ambientColors(now);
        auto oldTarget=ambTo;

        theme::ArtworkView view{};
        bool hasView = last && last->bgra.size() == Cover::size * Cover::size * 4;
        if (hasView) view={last->bgra.data(),last->bgra.size(),Cover::size,Cover::size};

        if (!adaptive || !hasView) {
            controller.clear_artwork();
        }
        if (config) {
            controller.set_config(themeConfig(a), (adaptive && hasView) ? serial : 0, (adaptive && hasView) ? &view : nullptr);
        } else if (adaptive && hasView) {
            controller.update_artwork(serial,view);
        }

        std::optional<theme::ExtractedPalette> const* activePal{};
        if (adaptive) {
            cachedAmbientArt.clear();
            localPalette.reset();
            activePal = &controller.palette();
        } else if (a.bgStyle > 0 && hasView) {
            if (cachedAmbientArt != last->bgra || !localPalette.has_value()) {
                localPalette = theme::extract_artwork_palette(view);
                cachedAmbientArt = last->bgra;
                ++ambientExtractions;
            }
            activePal = &localPalette;
        }

        auto& dest=controller.current();
        ambTo = buildAmbient(dest, activePal ? *activePal : std::optional<theme::ExtractedPalette>{});
        bool blendAmbient = configured && dest.is_dark==previousTheme.is_dark && a.bgStyle > 0 && !(previousAmbient == ambTo) &&
            (changed || a.preset!=look.preset || a.bgStyle!=look.bgStyle || a.accent!=look.accent);
        // A moving background keeps its own slow color change, whatever the interface profile.
        unsigned ambientMs=hasAmbientAnimation(a)?1200u:dest.motion.palette_crossfade_ms*2;
        if (!ambientMs || !a.bgStyle) ambFade.finish();
        else if (ambTo!=oldTarget || a.bgStyle!=look.bgStyle) {
            ambFrom=previousAmbient;
            ambFade={0,1,now,blendAmbient?ambientMs:0};
        }

        bool blend=configured && dest.is_dark==previousTheme.is_dark &&
            (changed || a.preset!=look.preset || a.accent!=look.accent);
        if (blend) {
            prior=previousTheme;
            fade={0,1,now,dest.motion.palette_crossfade_ms};
        } else if (!dest.motion.animations_enabled || dest.is_dark!=previousTheme.is_dark) fade.finish();
        if (!dest.motion.animations_enabled) lines.reveal.finish();
        look=a;
        configured=true;
        return true;
    }
};
}
