#include "frontend/SdlVideo.h"

#include "platform/Log.h"

#include "ft81x/Emulator.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace polypi
{
namespace
{
const char* kTag = "video";
constexpr int kScreenWidth = 800;
constexpr int kScreenHeight = 480;

SDL_RendererLogicalPresentation toSdl(FitMode mode)
{
    switch (mode)
    {
    case FitMode::kInteger: return SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
    case FitMode::kStretch: return SDL_LOGICAL_PRESENTATION_STRETCH;
    case FitMode::kLetterbox: break;
    }
    return SDL_LOGICAL_PRESENTATION_LETTERBOX;
}

SDL_ScaleMode toSdl(ScaleFilter filter)
{
    switch (filter)
    {
    case ScaleFilter::kNearest: return SDL_SCALEMODE_NEAREST;
    case ScaleFilter::kLinear: return SDL_SCALEMODE_LINEAR;
    case ScaleFilter::kPixelArt: break;
    }
    return SDL_SCALEMODE_PIXELART;
}
} // namespace

bool parseFitMode(const std::string& s, FitMode& out)
{
    if (s == "letterbox") out = FitMode::kLetterbox;
    else if (s == "integer") out = FitMode::kInteger;
    else if (s == "stretch") out = FitMode::kStretch;
    else return false;
    return true;
}

bool parseScaleFilter(const std::string& s, ScaleFilter& out)
{
    if (s == "pixelart") out = ScaleFilter::kPixelArt;
    else if (s == "nearest") out = ScaleFilter::kNearest;
    else if (s == "linear") out = ScaleFilter::kLinear;
    else return false;
    return true;
}

const char* toString(FitMode mode)
{
    switch (mode)
    {
    case FitMode::kInteger: return "integer";
    case FitMode::kStretch: return "stretch";
    case FitMode::kLetterbox: break;
    }
    return "letterbox";
}

const char* toString(ScaleFilter filter)
{
    switch (filter)
    {
    case ScaleFilter::kNearest: return "nearest";
    case ScaleFilter::kLinear: return "linear";
    case ScaleFilter::kPixelArt: break;
    }
    return "pixelart";
}

std::vector<SDL_FRect> FrameLayout::freeAreas(float minSize) const
{
    std::vector<SDL_FRect> out;
    for (const SDL_FRect& r : { left, right, top, bottom })
        if (r.w >= minSize && r.h >= minSize)
            out.push_back(r);
    return out;
}

SdlVideo::~SdlVideo()
{
    shutdown();
}

bool SdlVideo::init(const Options& options)
{
    opts = options;
    if (!opts.driver.empty())
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, opts.driver.c_str());
#if defined(__linux__)
    // SDL 3.4 takes X11 (XWayland) over Wayland unless the compositor has wp_fifo_v1, which labwc on
    // Debian 13 / Raspberry Pi OS (wlroots 0.18) lacks. In a Wayland session PolyPI wants a native Wayland
    // window; X11 is the fallback (no libwayland), and without a desktop SDL goes on to KMSDRM by itself.
    else if (const char* wl = std::getenv("WAYLAND_DISPLAY"); wl != nullptr && *wl != '\0')
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "wayland,x11");
#endif
    SDL_SetHint(SDL_HINT_APP_NAME, "PolyPI");
    // Wayland app_id / X11 WM_CLASS: matches polypi.desktop, so the desktop shows its name and icon.
    SDL_SetHint(SDL_HINT_APP_ID, "polypi");
    // The firmware has its own screen saver logic; the host's should not blank us.
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0");

    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        PLOG_E(kTag, "SDL_Init(VIDEO) failed: %s (no display? run with --display ft81x for headless)",
               SDL_GetError());
#if defined(__linux__)
        // On the console KMSDRM needs DRM master, which a desktop on another VT keeps (Raspberry Pi
        // OS with desktop: lightdm + labwc), so the screen looks absent although it is connected.
        if (std::getenv("WAYLAND_DISPLAY") == nullptr && std::getenv("DISPLAY") == nullptr)
            PLOG_E(kTag, "on the console the screen is free only when no desktop holds it: boot to the "
                         "console (setup_pi.sh --console, docs/raspberry-pi.md)");
#endif
        return false;
    }
    sdlInitialized = true;

    const char* driver = SDL_GetCurrentVideoDriver();
    const bool console = driver != nullptr && (std::strcmp(driver, "kmsdrm") == 0);
    const bool fullscreen = opts.fullscreen < 0 ? console : opts.fullscreen != 0;

    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (fullscreen)
        flags |= SDL_WINDOW_FULLSCREEN;
    else
        flags |= SDL_WINDOW_RESIZABLE;
    const int w = std::max(opts.windowWidth, 1), h = std::max(opts.windowHeight, 1);
    win = SDL_CreateWindow("PolyPI", w, h, flags);
    if (win == nullptr)
    {
        PLOG_E(kTag, "SDL_CreateWindow failed: %s", SDL_GetError());
        return false;
    }
    if (!fullscreen)
    {
        // The requested size is in output pixels: on a HiDPI desktop that is fewer window points.
        const float density = SDL_GetWindowPixelDensity(win);
        if (density > 1.01f)
            SDL_SetWindowSize(win, static_cast<int>(std::lround(w / density)),
                              static_cast<int>(std::lround(h / density)));
    }

    ren = SDL_CreateRenderer(win, nullptr);
    if (ren == nullptr)
    {
        PLOG_E(kTag, "SDL_CreateRenderer failed: %s", SDL_GetError());
        return false;
    }
    if (opts.vsync && !SDL_SetRenderVSync(ren, 1))
        PLOG_W(kTag, "vsync not available: %s", SDL_GetError());

    // RGBX: the emulator's 4th byte is the chip's internal alpha, not opacity.
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBX32, SDL_TEXTUREACCESS_STREAMING, kScreenWidth, kScreenHeight);
    if (tex == nullptr)
    {
        PLOG_E(kTag, "SDL_CreateTexture failed: %s", SDL_GetError());
        return false;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
    setScaleFilter(opts.filter);
    applyPresentation();
    // Keyboard only: the pointer would just sit over the picture.
    if (fullscreen)
        SDL_HideCursor();

    int ow = 0, oh = 0;
    SDL_GetRenderOutputSize(ren, &ow, &oh);
    PLOG_I(kTag, "%s, renderer %s, %s %dx%d px, fit %s, filter %s, vsync %s", driver ? driver : "?",
           SDL_GetRendererName(ren), fullscreen ? "fullscreen" : "window", ow, oh, toString(opts.fit),
           toString(opts.filter), opts.vsync ? "on" : "off");
    dirty = true;
    return true;
}

void SdlVideo::shutdown()
{
    if (tex != nullptr)
        SDL_DestroyTexture(tex);
    if (ren != nullptr)
        SDL_DestroyRenderer(ren);
    if (win != nullptr)
        SDL_DestroyWindow(win);
    tex = nullptr;
    ren = nullptr;
    win = nullptr;
    if (sdlInitialized)
        SDL_Quit();
    sdlInitialized = false;
}

void SdlVideo::setFitMode(FitMode mode)
{
    opts.fit = mode;
    if (ren != nullptr)
        applyPresentation();
    dirty = true;
}

void SdlVideo::setScaleFilter(ScaleFilter filter)
{
    opts.filter = filter;
    if (tex != nullptr && !SDL_SetTextureScaleMode(tex, toSdl(filter)))
    {
        PLOG_W(kTag, "scale mode %s not supported (%s), using nearest", toString(filter), SDL_GetError());
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    }
    dirty = true;
}

void SdlVideo::applyPresentation()
{
    SDL_SetRenderLogicalPresentation(ren, kScreenWidth, kScreenHeight, toSdl(opts.fit));
    updateLayout();
}

void SdlVideo::updateLayout()
{
    FrameLayout l;
    SDL_GetRenderOutputSize(ren, &l.outputWidth, &l.outputHeight);
    SDL_GetRenderLogicalPresentationRect(ren, &l.frame);
    const float W = static_cast<float>(l.outputWidth), H = static_cast<float>(l.outputHeight);
    const SDL_FRect& f = l.frame;
    const float right = f.x + f.w, bottom = f.y + f.h;
    l.left = { 0, 0, std::max(f.x, 0.0f), H };
    l.right = { right, 0, std::max(W - right, 0.0f), H };
    l.top = { f.x, 0, f.w, std::max(f.y, 0.0f) };
    l.bottom = { f.x, bottom, f.w, std::max(H - bottom, 0.0f) };
    frameLayout = l;
}

bool SdlVideo::pollEvents()
{
    bool keepRunning = true;
    SDL_Event e;
    while (SDL_PollEvent(&e))
    {
        if (eventHandler)
            eventHandler(e);
        switch (e.type)
        {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            keepRunning = false;
            break;
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            updateLayout();
            dirty = true;
            break;
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_SHOWN:
        case SDL_EVENT_RENDER_TARGETS_RESET:
        case SDL_EVENT_RENDER_DEVICE_RESET:
            dirty = true;
            break;
        default:
            break;
        }
    }
    return keepRunning;
}

void SdlVideo::uploadFrame(ft81x::Emulator& chip)
{
    const uint32_t frame = chip.frameNumber();
    if (!haveFrame || frame != shownFrame)
    {
        SDL_UpdateTexture(tex, nullptr, chip.framebuffer(), kScreenWidth * 4);
        shownFrame = frame;
        haveFrame = true;
        dirty = true;
    }
    if (opts.applyBacklight)
    {
        // REG_PWM_DUTY 0..128 dims the LCD backlight on the device.
        const uint8_t b = static_cast<uint8_t>(std::min<int>(chip.brightness(), 128) * 255 / 128);
        if (b != lastBrightness)
        {
            SDL_SetTextureColorMod(tex, b, b, b);
            lastBrightness = b;
            dirty = true;
        }
    }
}

void SdlVideo::draw()
{
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren); // the whole output, bars included
    SDL_RenderTexture(ren, tex, nullptr, nullptr);
    if (overlay)
    {
        // Overlays draw in output pixels around the frame.
        SDL_SetRenderLogicalPresentation(ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
        overlay(ren, frameLayout);
        SDL_SetRenderLogicalPresentation(ren, kScreenWidth, kScreenHeight, toSdl(opts.fit));
    }
}

bool SdlVideo::present(ft81x::Emulator& chip)
{
    if (ren == nullptr)
        return false;
    uploadFrame(chip);
    if (!dirty)
        return false;
    dirty = false;
    draw();
    SDL_RenderPresent(ren);
    ++presents;
    return true;
}

bool SdlVideo::saveScreenshot(ft81x::Emulator& chip, const std::string& path)
{
    if (ren == nullptr)
        return false;
    uploadFrame(chip);
    draw();
    // With logical presentation on, a null rect means the frame only; read the whole output.
    SDL_SetRenderLogicalPresentation(ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    SDL_Surface* shot = SDL_RenderReadPixels(ren, nullptr);
    SDL_SetRenderLogicalPresentation(ren, kScreenWidth, kScreenHeight, toSdl(opts.fit));
    bool ok = false;
    if (shot != nullptr)
    {
        SDL_Surface* rgb = SDL_ConvertSurface(shot, SDL_PIXELFORMAT_RGB24);
        ok = rgb != nullptr && SDL_SavePNG(rgb, path.c_str());
        if (ok)
            PLOG_I(kTag, "window (%dx%d px, fit %s, filter %s) saved to %s", rgb->w, rgb->h, toString(opts.fit),
                   toString(opts.filter), path.c_str());
        SDL_DestroySurface(rgb);
        SDL_DestroySurface(shot);
    }
    if (!ok)
        PLOG_E(kTag, "cannot save screenshot %s: %s", path.c_str(), SDL_GetError());
    SDL_RenderPresent(ren);
    ++presents;
    return ok;
}
} // namespace polypi
