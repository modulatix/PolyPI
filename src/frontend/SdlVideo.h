// SDL3 front end of the emulated screen: a window (desktop) or the whole display (KMSDRM on the Pi)
// showing the FT81x emulator's 800x480 picture as a streaming texture scaled by the GPU.
//
// Everything here runs on the main thread: pollEvents() and present() between Tracker::update() calls.
// The picture is placed with SDL_SetRenderLogicalPresentation (fit mode) and sampled with the chosen
// filter; whatever the picture does not cover is "free area" that overlays (pads, hints) may use.
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ft81x
{
class Emulator;
}

namespace polypi
{
// How the 800x480 picture fills the output.
enum class FitMode
{
    kLetterbox, // keep 5:3, as large as fits; bars on the sides (16:9) or top/bottom
    kInteger,   // keep 5:3, whole multiples only (1x, 2x...); borders on all sides
    kStretch,   // fill the whole output, distorted (~6% on 16:9); no free area
};

// How texels are sampled when scaled.
enum class ScaleFilter
{
    kPixelArt, // SDL_SCALEMODE_PIXELART: crisp edges, even pixel widths at fractional scales
    kNearest,
    kLinear,
};

bool parseFitMode(const std::string& s, FitMode& out);
bool parseScaleFilter(const std::string& s, ScaleFilter& out);
const char* toString(FitMode mode);
const char* toString(ScaleFilter filter);

// Where things are on the output, in output (render) pixels: on a HiDPI desktop that is device pixels,
// not window points. Recomputed on every resize.
struct FrameLayout
{
    int outputWidth = 0;
    int outputHeight = 0;
    SDL_FRect frame{};  // the tracker screen
    // Free areas around the frame. They do not overlap and, with the frame, cover the whole output:
    // left/right span the full height, top/bottom only the frame's columns. Empty ones have w or h 0.
    SDL_FRect left{};
    SDL_FRect right{};
    SDL_FRect top{};
    SDL_FRect bottom{};

    // The non-empty free areas (at least minSize pixels in both directions), left, right, top, bottom.
    std::vector<SDL_FRect> freeAreas(float minSize = 1.0f) const;
};

class SdlVideo
{
  public:
    struct Options
    {
        std::string driver;          // SDL video driver ("" = SDL's choice: cocoa, kmsdrm...)
        int fullscreen = -1;         // 1 on, 0 off, -1 auto (on for kmsdrm, off on a desktop)
        int windowWidth = 1600;      // initial window size in output pixels (HiDPI-aware)
        int windowHeight = 960;
        FitMode fit = FitMode::kLetterbox;
        ScaleFilter filter = ScaleFilter::kPixelArt;
        bool vsync = true;
        bool applyBacklight = true;  // dim the picture by the firmware's backlight (REG_PWM_DUTY)
    };

    // Drawn after the frame on every present, in output pixels (logical presentation is off while it
    // runs). Use layout's free areas; do not cover layout.frame.
    using OverlayFn = std::function<void(SDL_Renderer*, const FrameLayout&)>;

    SdlVideo() = default;
    ~SdlVideo();
    SdlVideo(const SdlVideo&) = delete;
    SdlVideo& operator=(const SdlVideo&) = delete;

    // Opens the window and renderer. False (and logs why) if there is no usable display.
    bool init(const Options& options);
    void shutdown();

    // Handles pending SDL events. Returns false once the window was closed (or SDL saw SIGINT).
    // Every event is also passed to the event handler (keyboard), which decides about quit keys.
    bool pollEvents();
    using EventFn = std::function<void(const SDL_Event&)>;
    void setEventHandler(EventFn fn) { eventHandler = std::move(fn); }

    // Uploads a new emulator frame if there is one and presents when anything changed (new frame,
    // resize, expose, requestRedraw). With vsync this blocks until the next vertical blank, so it
    // only blocks when there is something to show. Returns true if it presented.
    bool present(ft81x::Emulator& chip);
    // Forces the next present() to draw (overlays changed).
    void requestRedraw() { dirty = true; }

    // Renders the current picture (with overlays) and saves the output as PNG.
    bool saveScreenshot(ft81x::Emulator& chip, const std::string& path);

    void setFitMode(FitMode mode);
    void setScaleFilter(ScaleFilter filter);
    FitMode fitMode() const { return opts.fit; }
    ScaleFilter scaleFilter() const { return opts.filter; }

    const FrameLayout& layout() const { return frameLayout; }
    void setOverlay(OverlayFn fn) { overlay = std::move(fn); dirty = true; }

    SDL_Window* window() const { return win; }
    SDL_Renderer* renderer() const { return ren; }
    uint64_t presentedFrames() const { return presents; }

  private:
    void applyPresentation();
    void updateLayout();
    void uploadFrame(ft81x::Emulator& chip);
    void draw();

    Options opts;
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex = nullptr;
    FrameLayout frameLayout;
    OverlayFn overlay;
    EventFn eventHandler;
    uint32_t shownFrame = 0;
    bool haveFrame = false;
    bool dirty = true;
    bool sdlInitialized = false;
    uint8_t lastBrightness = 255;
    uint64_t presents = 0;
};
} // namespace polypi
