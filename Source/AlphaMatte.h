#pragma once

#include <algorithm>
#include <cmath>

// Turns the renderer's opaque picture into one with an alpha channel, for
// transparent exports (VideoExporter) and the After Effects / Resolve
// plug-ins (Host/Core). The renderer paints a background; a matte decides how
// much of each pixel is picture and how much is that background.
//
//   light  glow on black: alpha is the pixel's brightness (like a screen
//          blend), so CRT, neon and visualizer looks lay over footage as they
//          look on black. Right for any look with a dark background.
//   key    removes the background colour (found in the frame's corners):
//          alpha is the distance from it. For paper and material looks.
namespace AlphaMatte
{
enum class Mode { opaque, light, key };

struct Settings
{
    Mode mode = Mode::light;
    float threshold = 0.03f; // Below this (brightness, or distance from the background) the pixel is transparent.
    float softness = 0.25f;  // Key mode's edge ramp.
    float gain = 1.0f;       // More makes the alpha denser.
};

struct Background { float r = 0.0f, g = 0.0f, b = 0.0f; };

// A pixel with premultiplied colour, each 0-1.
struct Pixel { float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f; };

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// The frame's background colour: the mean of its four corners. `colourAt(x, y, r, g, b)`
// reads a 0-1 colour.
template <typename ColourAt>
Background estimateBackground(int width, int height, ColourAt&& colourAt)
{
    const int patch = std::max(1, std::min(8, std::min(width, height) / 4));
    Background background;
    int count = 0;
    for (int corner = 0; corner < 4; ++corner)
        for (int j = 0; j < patch; ++j)
            for (int i = 0; i < patch; ++i)
            {
                const int x = (corner & 1) ? width - 1 - i : i;
                const int y = (corner & 2) ? height - 1 - j : j;
                float r, g, b;
                colourAt(x, y, r, g, b);
                background.r += r; background.g += g; background.b += b;
                ++count;
            }
    background.r /= (float)count; background.g /= (float)count; background.b /= (float)count;
    return background;
}

inline float smoothStep(float edge0, float edge1, float x)
{
    if (edge1 <= edge0) return x >= edge1 ? 1.0f : 0.0f;
    const float t = clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

inline Pixel apply(const Settings& s, const Background& background, float r, float g, float b)
{
    const float threshold = clamp01(s.threshold);
    const float gain = std::max(0.0f, s.gain);
    Pixel out { r, g, b, 1.0f };
    if (s.mode == Mode::light)
    {
        const float peak = std::max({ r, g, b });
        out.a = clamp01((peak - threshold) / std::max(1.0e-4f, 1.0f - threshold) * gain);
        const float scale = peak > 1.0e-5f ? out.a / peak : 0.0f;
        out.r = r * scale; out.g = g * scale; out.b = b * scale;
    }
    else if (s.mode == Mode::key)
    {
        const float distance = std::max({ std::abs(r - background.r), std::abs(g - background.g), std::abs(b - background.b) });
        out.a = clamp01(smoothStep(threshold, threshold + clamp01(s.softness) + 1.0e-4f, distance) * gain);
        out.r = r * out.a; out.g = g * out.a; out.b = b * out.a;
    }
    return out;
}

// The colour without the alpha folded in: what video codecs with alpha (ProRes
// 4444, VP9) store. Transparent pixels get black.
inline Pixel unpremultiply(const Pixel& p)
{
    if (p.a <= 1.0e-5f) return { 0.0f, 0.0f, 0.0f, 0.0f };
    return { clamp01(p.r / p.a), clamp01(p.g / p.a), clamp01(p.b / p.a), p.a };
}
}
