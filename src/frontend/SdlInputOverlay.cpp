// SdlInput: what it draws around and over the tracker screen - the layer indicator, MIDI activity,
// the pad grid (side bars or translucent over the screen), hints, the corner tag and the F1 help -
// and the pad palette every grid shares. Event handling is in SdlInput.cpp.
#include "frontend/SdlInput.h"

#include "platform/PlatformImpl.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace polypi
{
namespace
{
constexpr int kGlyph = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE; // 8 px
constexpr uint16_t kCapsLockScancode = 57;

struct Hint
{
    std::string keys;
    const char* what;
};

void fill(SDL_Renderer* r, const SDL_FRect& rect, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t a = 255)
{
    SDL_SetRenderDrawColor(r, cr, cg, cb, a);
    SDL_RenderFillRect(r, &rect);
}

void outline(SDL_Renderer* r, const SDL_FRect& rect, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t a = 255)
{
    SDL_SetRenderDrawColor(r, cr, cg, cb, a);
    SDL_RenderRect(r, &rect);
}

bool usable(const SDL_FRect& a, float minSize)
{
    return a.w >= minSize && a.h >= minSize;
}
} // namespace

// ---- the pad palette (all grids)
namespace
{
constexpr PadColors::Rgb kPadUnlit{ 32, 32, 32 };
constexpr PadColors::Rgb kPadLit{ 255, 140, 30 }; // full brightness; dimmer levels scale it
constexpr PadColors::Rgb kPadPressed{ 255, 255, 255 };
constexpr PadColors::Rgb kPadBorder{ 150, 90, 20 };
constexpr PadColors::Rgb kLabelPressed{ 0, 0, 0 };
constexpr PadColors::Rgb kLabelLit{ 20, 10, 0 };
constexpr PadColors::Rgb kLabelActive{ 220, 220, 220 };
constexpr PadColors::Rgb kLabelInactive{ 90, 90, 90 };
} // namespace

PadColors padColors(bool pressed, uint8_t level, bool active)
{
    PadColors c{ kPadUnlit, active ? kLabelActive : kLabelInactive, kPadBorder, active && !pressed };
    if (pressed)
    {
        c.fill = kPadPressed;
        c.label = kLabelPressed;
    }
    else if (level > 0)
    {
        const float k = 0.35f + 0.65f * std::min(1.0f, level / 96.0f);
        c.fill = { static_cast<uint8_t>(kPadLit.r * k), static_cast<uint8_t>(kPadLit.g * k),
                   static_cast<uint8_t>(kPadLit.b * k) };
        c.label = kLabelLit;
    }
    return c;
}

bool parsePadOverlay(const std::string& s, PadOverlay& out)
{
    if (s == "bottom") out = PadOverlay::kBottom;
    else if (s == "top") out = PadOverlay::kTop;
    else if (s == "side") out = PadOverlay::kSide;
    else if (s == "off" || s == "none") out = PadOverlay::kOff;
    else return false;
    return true;
}

const char* toString(PadOverlay mode)
{
    switch (mode)
    {
    case PadOverlay::kBottom: return "bottom";
    case PadOverlay::kTop: return "top";
    case PadOverlay::kSide: return "side";
    case PadOverlay::kOff: return "off";
    }
    return "?";
}

std::string prettyKey(const std::string& chord)
{
    struct Pretty
    {
        const char* from;
        const char* to;
    };
    static const Pretty kPretty[] = {
        { "CTRL", "Ctrl" },       { "ALT", "Alt" },         { "GUI", "Cmd" },       { "PAGEUP", "PgUp" },
        { "PAGEDOWN", "PgDn" },   { "BACKSPACE", "Bksp" },  { "CAPSLOCK", "Caps" }, { "LSHIFT", "LShift" },
        { "RSHIFT", "RShift" },   { "LALT", "LAlt" },       { "RALT", "RAlt" },     { "LCTRL", "LCtrl" },
        { "RCTRL", "RCtrl" },     { "ENTER", "Enter" },     { "SPACE", "Space" },   { "DELETE", "Del" },
        { "INSERT", "Ins" },      { "HOME", "Home" },       { "END", "End" },       { "UP", "Up" },
        { "DOWN", "Down" },       { "LEFT", "Left" },       { "RIGHT", "Right" },   { "KP_PLUS", "Num+" },
        { "KP_MINUS", "Num-" },   { "ESC", "Esc" },         { "TAB", "Tab" },       { "MINUS", "-" },
        { "EQUALS", "=" },        { "LBRACKET", "[" },      { "RBRACKET", "]" },    { "BACKSLASH", "\\" },
        { "SEMICOLON", ";" },     { "APOSTROPHE", "'" },    { "GRAVE", "`" },       { "COMMA", "," },
        { "PERIOD", "." },        { "SLASH", "/" },
    };
    std::string out;
    size_t start = 0;
    while (start <= chord.size())
    {
        size_t plus = chord.find('+', start);
        if (plus == std::string::npos)
            plus = chord.size();
        std::string part = chord.substr(start, plus - start);
        for (const Pretty& p : kPretty)
            if (part == p.from)
            {
                part = p.to;
                break;
            }
        if (!out.empty())
            out += '+';
        out += part;
        start = plus + 1;
    }
    return out;
}

std::string SdlInput::keys(const char* action, int maxKeys) const
{
    const ActionInfo* info = Keymap::findAction(action);
    if (info == nullptr)
        return "";
    std::string s;
    int n = 0;
    for (const KeyChord& c : map.keysFor(info->action))
    {
        if (n++ >= maxKeys)
            break;
        if (!s.empty())
            s += ' ';
        s += prettyKey(Keymap::chordName(c));
    }
    return s.empty() ? "-" : s;
}

void SdlInput::text(SDL_Renderer* r, float x, float y, const std::string& s, int scale, Rgb c, uint8_t alpha)
{
    scale = std::max(1, scale);
    SDL_SetRenderScale(r, static_cast<float>(scale), static_cast<float>(scale));
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, alpha);
    SDL_RenderDebugText(r, std::floor(x / scale), std::floor(y / scale), s.c_str());
    SDL_SetRenderScale(r, 1.0f, 1.0f);
}

// ---------------------------------------------------------------- overlay

void SdlInput::draw(SDL_Renderer* r, const FrameLayout& layout)
{
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
    // Where the grid fits best: right, left, bottom, top (the indicator goes to the opposite side).
    const SDL_FRect areas[4] = { layout.right, layout.left, layout.bottom, layout.top };
    const int opposite[4] = { 1, 0, 3, 2 };
    int gridArea = -1;
    bool transposed = false;
    float bestCell = 0, cellW = 0, cellH = 0;
    for (int i = 0; i < 4; ++i)
    {
        const SDL_FRect& a = areas[i];
        if (a.w <= 0 || a.h <= 0)
            continue;
        const float m = 6;
        const float horiz = std::min((a.w - 2 * m) / Keymap::kPadColumns, (a.h - 2 * m) / Keymap::kPadRows);
        const float vert = std::min((a.w - 2 * m) / Keymap::kPadRows, (a.h - 2 * m) / Keymap::kPadColumns);
        const float cell = std::min(64.0f, std::max(horiz, vert));
        if (cell > bestCell + 0.5f)
        {
            bestCell = cell;
            gridArea = i;
            transposed = vert > horiz;
            // In a narrow bar the cells may stretch along it (up to 2.5:1) to be easier to see.
            const float across = std::min(64.0f, transposed ? (a.w - 2 * m) / Keymap::kPadRows
                                                            : (a.h - 2 * m) / Keymap::kPadRows);
            const float along = std::min(across * 2.5f, transposed ? (a.h - 2 * m) / Keymap::kPadColumns
                                                                   : (a.w - 2 * m) / Keymap::kPadColumns);
            cellW = std::floor(transposed ? across : along);
            cellH = std::floor(transposed ? along : across);
        }
    }
    if (padOverlay.mode == PadOverlay::kSide && gridArea >= 0 && bestCell >= 10)
    {
        drawPadGrid(r, areas[gridArea], transposed, cellW, cellH);
        const SDL_FRect& info = areas[opposite[gridArea]];
        if (usable(info, 20))
        {
            drawIndicator(r, info, info.h > info.w);
            drawHints(r, info, drawMidiActivity(r, info));
        }
        else
            drawCornerTag(r, layout);
    }
    else
    {
        // The largest free area; on a tie the left one (where it is in side mode too).
        int infoArea = -1;
        for (int i : { 1, 0, 3, 2 })
            if (usable(areas[i], 20) && (infoArea < 0 || areas[i].w * areas[i].h > areas[infoArea].w * areas[infoArea].h))
                infoArea = i;
        if (infoArea >= 0)
        {
            drawIndicator(r, areas[infoArea], areas[infoArea].h > areas[infoArea].w);
            drawHints(r, areas[infoArea], drawMidiActivity(r, areas[infoArea]));
        }
        else
            drawCornerTag(r, layout);
    }
    if (settings.isOpen())
    {
        settings.draw(r, layout);
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
        return;
    }
    if (frameGridVisible() && !kb.helpVisible())
        drawFrameGrid(r, layout);
    if (kb.helpVisible())
        drawHelp(r, layout, true);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
}

bool SdlInput::frameGridVisible() const
{
    return (padOverlay.mode == PadOverlay::kBottom || padOverlay.mode == PadOverlay::kTop) && kb.padsLayer() &&
           !kb.escapeHeld() && !gridHidden;
}

void SdlInput::drawFrameGrid(SDL_Renderer* r, const FrameLayout& layout)
{
    // The keyboard's own shape (4 rows of 12) across the whole width of the screen, a quarter of its
    // height, at the bottom (or top).
    const SDL_FRect& f = layout.frame;
    const float m = std::floor(std::max(2.0f, f.h * 0.006f));
    const float h = std::floor(f.h * 0.25f);
    const SDL_FRect area{ f.x + m, padOverlay.mode == PadOverlay::kTop ? f.y + m : f.y + f.h - h - m, f.w - 2 * m, h };
    const float cellW = std::floor(area.w / Keymap::kPadColumns);
    const float cellH = std::floor(area.h / Keymap::kPadRows);
    drawPadGrid(r, area, false, cellW, cellH, std::clamp(padOverlay.opacity, 0.05f, 1.0f));
}

// The "PADS" badge at the top of an info area; the status line under it says why the layer is on.
// hintsTop (member-less: computed again by drawHints) = badge bottom + status line.
namespace
{
struct BadgeGeometry
{
    SDL_FRect box;
    int scale;
    bool stacked; // letters one under another (narrow side bars)
    float bottom; // below the status line
};

BadgeGeometry badgeGeometry(const SDL_FRect& area, bool vertical)
{
    BadgeGeometry g{};
    const float m = std::max(4.0f, std::floor(std::min(area.w, area.h) * 0.08f));
    const float inner = area.w - 2 * m;
    int sH = static_cast<int>(inner / (4 * kGlyph + 8));
    if (!vertical)
        sH = std::min(sH, static_cast<int>((area.h - 2 * m) / (kGlyph + 8)));
    if (sH >= 2 || !vertical)
    {
        g.scale = std::clamp(sH, 1, 6);
        g.stacked = false;
        const float w = 4 * kGlyph * g.scale + 4.0f * g.scale + 8;
        const float h = kGlyph * g.scale + 4.0f * g.scale + 4;
        g.box = { area.x + std::floor((area.w - w) / 2), area.y + m, w, h };
    }
    else
    {
        int s = static_cast<int>((inner - 8) / kGlyph);
        s = std::clamp(s, 1, 8);
        s = std::min(s, std::max(1, static_cast<int>(area.h * 0.35f / (4 * kGlyph + 6))));
        g.scale = s;
        g.stacked = true;
        const float w = kGlyph * s + 2.0f * s + 8;
        const float h = 4 * (kGlyph * s + 2.0f * s) + 8;
        g.box = { area.x + std::floor((area.w - w) / 2), area.y + m, w, h };
    }
    g.bottom = g.box.y + g.box.h + 6 + kGlyph + 10;
    return g;
}
} // namespace

void SdlInput::drawIndicator(SDL_Renderer* r, const SDL_FRect& area, bool vertical)
{
    const BadgeGeometry g = badgeGeometry(area, vertical);
    const bool on = kb.padsLayer();
    const Rgb ink = on ? Rgb{ 20, 12, 0 } : Rgb{ 85, 85, 85 };
    if (on)
        fill(r, g.box, 255, 150, 30);
    else
        outline(r, g.box, 70, 70, 70);
    const int s = g.scale;
    if (g.stacked)
    {
        const char* letters[4] = { "P", "A", "D", "S" };
        for (int i = 0; i < 4; ++i)
            text(r, g.box.x + 4 + s, g.box.y + 4 + i * (kGlyph * s + 2.0f * s) + s, letters[i], s, ink);
    }
    else
        text(r, g.box.x + 4 + 2.0f * s, g.box.y + 2 + 2.0f * s, "PADS", s, ink);

    // Why the layer is on (or how to turn it on), centered under the badge.
    std::string status;
    if (kb.escapeHeld() && on)
        status = "MAIN";
    else if (on)
        status = kb.padsLocked() ? (map.layerKey(kLayerLock) == kCapsLockScancode ? "CAPS" : "LOCK") : "HOLD";
    else
        status = "OFF";
    const float tw = static_cast<float>(status.size() * kGlyph);
    if (tw <= area.w)
        text(r, area.x + std::floor((area.w - tw) / 2), g.box.y + g.box.h + 6, status, 1,
             on ? Rgb{ 255, 170, 60 } : Rgb{ 110, 110, 110 });
}

float SdlInput::drawMidiActivity(SDL_Renderer* r, const SDL_FRect& area)
{
    if ((midiShown & 4) == 0)
        return 0;
    const float m = std::max(4.0f, std::floor(std::min(area.w, area.h) * 0.08f));
    const float inner = area.w - 2 * m;
    int s = inner >= 2 * (3 * kGlyph * 2 + 12) + 8 ? 2 : 1;
    const float boxW = 3 * kGlyph * s + 4.0f * s + 4, boxH = kGlyph * s + 4.0f * s;
    const bool sideBySide = inner >= 2 * boxW + 4 * s;
    const float labelH = kGlyph * s + 4.0f * s;
    const float h = labelH + (sideBySide ? boxH : 2 * boxH + 3 * s);
    if (h + 2 * m > area.h * 0.45f || inner < boxW)
        return 0; // no room: no indicator
    const float top = area.y + area.h - m - h;
    const int connected = midiShown >> 3;
    const std::string label = connected > 0 ? "MIDI " + std::to_string(connected) : "MIDI -";
    const float lw = static_cast<float>(label.size() * kGlyph * s);
    text(r, area.x + std::floor((area.w - lw) / 2), top, label, s, connected > 0 ? Rgb{ 255, 170, 60 } : Rgb{ 110, 110, 110 });
    const char* names[2] = { "IN", "OUT" };
    const bool lit[2] = { (midiShown & 1) != 0, (midiShown & 2) != 0 };
    for (int i = 0; i < 2; ++i)
    {
        SDL_FRect box;
        if (sideBySide)
            box = { area.x + std::floor((area.w - (2 * boxW + 4 * s)) / 2) + i * (boxW + 4 * s), top + labelH, boxW, boxH };
        else
            box = { area.x + std::floor((area.w - boxW) / 2), top + labelH + i * (boxH + 3 * s), boxW, boxH };
        if (lit[i])
            fill(r, box, 255, 150, 30);
        else
            outline(r, box, 70, 70, 70);
        const float tw = static_cast<float>(std::strlen(names[i]) * kGlyph * s);
        text(r, box.x + std::floor((box.w - tw) / 2), box.y + 2.0f * s, names[i], s,
             lit[i] ? Rgb{ 20, 12, 0 } : Rgb{ 110, 110, 110 });
    }
    return h + m;
}

void SdlInput::drawHints(SDL_Renderer* r, const SDL_FRect& area, float reserveBottom)
{
    const BadgeGeometry g = badgeGeometry(area, area.h > area.w);
    std::vector<Hint> hints;
    if (settings.isOpen())
    {
        hints = {
            { "Up/Down", "Select" },     { "Left/Right", "Change" }, { "Enter", "Open/edit" },
            { "Tab", "Next page" },      { "Shift+Tab", "Prev page" }, { "Bksp", "Folder up" },
            { "Esc", "Back/close" },     { keys("menu", 1), "Close" },
        };
    }
    else if (kb.padsLayer() && !kb.escapeHeld())
    {
        hints = {
            { "1..= Q..] A..' Z../", "Pads" },
            { prettyKey(map.layerKey(kLayerEscape) ? Keymap::nameFromScancode(map.layerKey(kLayerEscape)) : "-") +
                "+Q/A", "Encoder" },
            { prettyKey(map.layerKey(kLayerEscape) ? Keymap::nameFromScancode(map.layerKey(kLayerEscape)) : "-") +
                "+key", "Main key" },
            { "Arrows", "Cursor" },
            { keys("play", 1), "Play" },
            { keys("insert", 1), "Insert" },
            { keys("note", 1) + " " + keys("instr", 1), "Note Instr" },
            { keys("fx1", 1) + " " + keys("fx2", 1), "Fx1 Fx2" },
            { keys("pads_lock", 1), "Pads off" },
            { keys("help", 1), "Help" },
        };
    }
    else
    {
        hints = {
            { "Arrows", "Cursor" },
            { keys("encoder_up", 1) + "/" + keys("encoder_down", 1), "Encoder" },
            { keys("encoder_big_up", 1) + "/" + keys("encoder_big_down", 1).substr(keys("encoder_big_down", 1).rfind('+') + 1), "Big step" },
            { keys("play", 1), "Play" },
            { keys("rec", 1), "Rec" },
            { keys("shift", 1), "Shift" },
            { "1..8", "Screen btns" },
            { keys("pattern", 1) + " " + keys("song", 1), "Pattern Song" },
            { "F4..F11", "Modes" },
            { keys("pads_lock", 1) + " / " + keys("pads_hold", 1), "Pads" },
            { keys("help", 1), "Help" },
        };
    }
    const float m = std::max(4.0f, std::floor(std::min(area.w, area.h) * 0.08f));
    const float inner = area.w - 2 * m;
    // One line per hint if "keys  what" fits, else the key over its meaning.
    int scale = inner >= 2 * kGlyph * 26 ? 2 : 1;
    const bool oneLine = inner >= scale * kGlyph * 24;
    const float lineH = kGlyph * scale + 3.0f * scale;
    float y = g.bottom + 4;
    const size_t maxChars = static_cast<size_t>(std::max(1.0f, inner / (kGlyph * scale)));
    for (const Hint& h : hints)
    {
        const float need = oneLine ? lineH : 2 * lineH;
        if (y + need > area.y + area.h - m - reserveBottom)
            break;
        if (oneLine)
        {
            text(r, area.x + m, y, h.keys.substr(0, 11), scale, { 235, 235, 235 });
            text(r, area.x + m + 12 * kGlyph * scale, y, std::string(h.what).substr(0, maxChars > 12 ? maxChars - 12 : 0),
                 scale, { 140, 140, 140 });
            y += lineH + 2;
        }
        else
        {
            text(r, area.x + m, y, h.keys.substr(0, maxChars), scale, { 235, 235, 235 });
            text(r, area.x + m, y + lineH, std::string(h.what).substr(0, maxChars), scale, { 140, 140, 140 });
            y += 2 * lineH + 4;
        }
    }
}

void SdlInput::drawPadGrid(SDL_Renderer* r, const SDL_FRect& area, bool transposed, float cellW, float cellH,
                           float opacity)
{
    const bool translucent = opacity < 0.999f;
    SDL_SetRenderDrawBlendMode(r, translucent ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
    auto alphaOf = [](float a) { return static_cast<uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255)); };
    // Colours come from padColors() for every grid; translucency is the only difference over the screen:
    // unlit pads at `opacity`, lit and pressed pads, borders and labels stronger to stay readable.
    const uint8_t aBase = alphaOf(opacity);
    const uint8_t aLit = alphaOf(translucent ? opacity + 0.3f : 1.0f);
    const uint8_t aPressed = alphaOf(translucent ? opacity + 0.5f : 1.0f);
    const uint8_t aInk = alphaOf(translucent ? opacity + 0.5f : 1.0f);
    const int cols = transposed ? Keymap::kPadRows : Keymap::kPadColumns;
    const int rows = transposed ? Keymap::kPadColumns : Keymap::kPadRows;
    const float cell = std::min(cellW, cellH);
    const float gap = std::max(1.0f, std::floor(cell * 0.12f));
    const float gw = cols * cellW, gh = rows * cellH;
    const float x0 = area.x + std::floor((area.w - gw) / 2);
    const float y0 = area.y + std::floor((area.h - gh) / 2);
    const bool active = kb.padsLayer() && !kb.escapeHeld();
    const LedsImpl& leds = platform.ledsImpl();
    SwitchGroupImpl& pads = platform.padsImpl();
    const int labelScale = std::clamp(static_cast<int>(cell / 22), 1, 4);
    for (int p = 0; p < Keymap::kPadCount; ++p)
    {
        const int row = p / Keymap::kPadColumns, col = p % Keymap::kPadColumns;
        const int cx = transposed ? row : col;
        const int cy = transposed ? col : row;
        const SDL_FRect rect{ x0 + cx * cellW + gap / 2, y0 + cy * cellH + gap / 2, cellW - gap, cellH - gap };
        const bool pressed = pads.isDown(p);
        const uint8_t level = leds.level(p);
        const PadColors c = padColors(pressed, level, active);
        fill(r, rect, c.fill.r, c.fill.g, c.fill.b, pressed ? aPressed : level > 0 ? aLit : aBase);
        if (c.hasBorder)
            outline(r, rect, c.border.r, c.border.g, c.border.b, aLit);
        const std::vector<KeyChord> keysOfPad = map.keysFor({ ActionKind::kPad, p });
        if (keysOfPad.empty() || cell < 11)
            continue;
        std::string label = Keymap::keyLabel(keysOfPad.front().scancode);
        const int s = (label.size() * kGlyph * labelScale <= rect.w - 2) ? labelScale : 1;
        if (label.size() * kGlyph * s > rect.w - 2)
            label = label.substr(0, 1);
        const float tx = rect.x + std::floor((rect.w - label.size() * kGlyph * s) / 2);
        const float ty = rect.y + std::floor((rect.h - kGlyph * s) / 2);
        text(r, tx, ty, label, s, { c.label.r, c.label.g, c.label.b }, aInk);
    }
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
}

void SdlInput::drawCornerTag(SDL_Renderer* r, const FrameLayout& layout)
{
    if (!kb.padsLayer())
        return;
    // Small, in the top bar of the tracker screen where the firmware draws nothing (between the
    // song position in the middle and the pattern number on the right).
    const int s = layout.outputHeight >= 900 ? 2 : 1;
    const float w = 4 * kGlyph * s + 6.0f * s, h = kGlyph * s + 4.0f * s;
    const SDL_FRect& f = layout.frame;
    const float topBar = f.h * 24.0f / 480.0f; // the header is ~24 of 480 lines
    const SDL_FRect box{ std::floor(f.x + f.w * 0.72f), std::floor(f.y + std::max(1.0f, (topBar - h) / 2)), w, h };
    fill(r, box, 255, 150, 30);
    text(r, box.x + 3.0f * s, box.y + 2.0f * s, kb.escapeHeld() ? "MAIN" : "PADS", s, { 20, 12, 0 });
}

void SdlInput::drawHelp(SDL_Renderer* r, const FrameLayout& layout, bool withGrid)
{
    const SDL_FRect& f = layout.frame;
    const int s = f.h >= 900 ? 2 : 1;
    const float lineH = (kGlyph + 4.0f) * s;
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    const SDL_FRect panel{ f.x + f.w * 0.04f, f.y + f.h * 0.04f, f.w * 0.92f, f.h * 0.92f };
    using P = menu::Painter; // one palette for the F1 help and the settings menu
    fill(r, panel, P::kPanel.r, P::kPanel.g, P::kPanel.b, P::kPanelAlpha);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
    outline(r, panel, P::kAccent.r, P::kAccent.g, P::kAccent.b);

    const float pad = 10.0f * s;
    float y = panel.y + pad;
    const Rgb title{ P::kTitle.r, P::kTitle.g, P::kTitle.b }, keyInk{ P::kInk.r, P::kInk.g, P::kInk.b },
      whatInk{ P::kDim.r, P::kDim.g, P::kDim.b };
    text(r, panel.x + pad, y, std::string("PolyPI keys - ") + (kb.padsLayer() ? "PADS layer" : "main layer") +
                                 "   (" + keys("help", 1) + " closes)", s, title);
    y += lineH * 1.5f;
    const std::string esc = map.layerKey(kLayerEscape) ? prettyKey(Keymap::nameFromScancode(map.layerKey(kLayerEscape))) : "-";
    text(r, panel.x + pad, y,
         "PADS layer: " + keys("pads_lock", 1) + " toggles, " + keys("pads_hold", 1) +
           " while held. In it the QWERTY rows are the pads;", s, whatInk);
    y += lineH;
    text(r, panel.x + pad, y, "keys without a pad work as below, " + esc + "+key = main key (" + esc + "+Q/A = encoder).",
         s, whatInk);
    y += lineH * 1.5f;

    // All main-layer actions, two columns.
    std::vector<Hint> rows;
    std::string screens;
    for (const ActionInfo& a : Keymap::actions())
    {
        if (a.action.kind == ActionKind::kPad)
            continue;
        const std::string name = a.name;
        if (name.rfind("screen", 0) == 0)
        {
            screens += (screens.empty() ? "" : " ") + keys(a.name, 1);
            if (name == "screen8")
                rows.push_back({ screens, "Screen buttons 1-8" });
            continue;
        }
        rows.push_back({ keys(a.name, 2), a.description });
    }
    const float colW = (panel.w - 2 * pad) / 2;
    const float keyW = 21.0f * kGlyph * s;
    const float gridH = withGrid ? std::min(panel.h * 0.32f, (colW * 2) / Keymap::kPadColumns * Keymap::kPadRows) : 0;
    const float listBottom = panel.y + panel.h - pad - gridH - (withGrid ? lineH : 0);
    const size_t perCol = (rows.size() + 1) / 2;
    const size_t maxKeyChars = static_cast<size_t>(keyW / (kGlyph * s)) - 1;
    for (size_t i = 0; i < rows.size(); ++i)
    {
        const size_t col = i / perCol, row = i % perCol;
        const float x = panel.x + pad + col * colW;
        const float yy = y + row * lineH;
        if (yy + lineH > listBottom)
            continue;
        text(r, x, yy, rows[i].keys.substr(0, maxKeyChars), s, keyInk);
        text(r, x + keyW, yy, rows[i].what, s, whatInk);
    }
    if (withGrid)
    {
        const SDL_FRect gridArea{ panel.x + pad, panel.y + panel.h - pad - gridH, panel.w - 2 * pad, gridH };
        const float cell = std::floor(std::min(gridArea.w / Keymap::kPadColumns, gridArea.h / Keymap::kPadRows));
        drawPadGrid(r, gridArea, false, cell, cell);
    }
}

} // namespace polypi
