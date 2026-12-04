// Port menu building blocks: text clipping, key events, the Painter and the row types of a Page.
#include "frontend/menu/PortMenu.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace polypi
{
namespace menu
{
namespace
{
constexpr int kGlyph = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE; // 8 px
} // namespace

std::string clipRight(const std::string& s, size_t n)
{
    if (s.size() <= n)
        return s;
    if (n <= 3)
        return s.substr(0, n);
    return s.substr(0, n - 3) + "...";
}

std::string clipLeft(const std::string& s, size_t n)
{
    if (s.size() <= n)
        return s;
    if (n <= 3)
        return s.substr(s.size() - n);
    return "..." + s.substr(s.size() - (n - 3));
}

Key keyFromEvent(const SDL_KeyboardEvent& e)
{
    Key k;
    k.scancode = static_cast<uint16_t>(e.scancode);
    k.shift = (e.mod & SDL_KMOD_SHIFT) != 0;
    k.ctrl = (e.mod & SDL_KMOD_CTRL) != 0;
    k.alt = (e.mod & SDL_KMOD_ALT) != 0;
    switch (e.scancode)
    {
    case SDL_SCANCODE_UP: k.code = Key::kUp; break;
    case SDL_SCANCODE_DOWN: k.code = Key::kDown; break;
    case SDL_SCANCODE_LEFT: k.code = Key::kLeft; break;
    case SDL_SCANCODE_RIGHT: k.code = Key::kRight; break;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER: k.code = Key::kEnter; break;
    case SDL_SCANCODE_BACKSPACE: k.code = Key::kBackspace; break;
    case SDL_SCANCODE_DELETE: k.code = Key::kDelete; break;
    case SDL_SCANCODE_ESCAPE: k.code = Key::kEscape; break;
    case SDL_SCANCODE_TAB: k.code = Key::kTab; break;
    case SDL_SCANCODE_HOME: k.code = Key::kHome; break;
    case SDL_SCANCODE_END: k.code = Key::kEnd; break;
    case SDL_SCANCODE_PAGEUP: k.code = Key::kPageUp; break;
    case SDL_SCANCODE_PAGEDOWN: k.code = Key::kPageDown; break;
    default: break;
    }
    return k;
}

// ================================================================ painter

Painter::Painter(SDL_Renderer* r, int scale) : ren(r), s(std::max(1, scale)) {}

float Painter::charW() const { return static_cast<float>(kGlyph * s); }
float Painter::lineH() const { return (kGlyph + 4.0f) * s; }

size_t Painter::fit(float w) const { return w <= 0 ? 0 : static_cast<size_t>(w / charW()); }

void Painter::text(float x, float y, const std::string& str, Rgb c, uint8_t alpha) const
{
    SDL_SetRenderScale(ren, static_cast<float>(s), static_cast<float>(s));
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, alpha);
    SDL_RenderDebugText(ren, std::floor(x / s), std::floor(y / s), str.c_str());
    SDL_SetRenderScale(ren, 1.0f, 1.0f);
}

void Painter::fill(const SDL_FRect& rc, Rgb c, uint8_t alpha) const
{
    SDL_SetRenderDrawBlendMode(ren, alpha < 255 ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, alpha);
    SDL_RenderFillRect(ren, &rc);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
}

void Painter::outline(const SDL_FRect& rc, Rgb c) const
{
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, 255);
    for (int i = 0; i < s; ++i)
    {
        const SDL_FRect in{ rc.x + i, rc.y + i, rc.w - 2.0f * i, rc.h - 2.0f * i };
        SDL_RenderRect(ren, &in);
    }
}

// ================================================================ rows

namespace
{
class HeadingRow : public Row
{
  public:
    using Row::Row;
    bool selectable() const override { return false; }
    bool isHeading() const override { return true; }
};

class InfoRow : public Row
{
  public:
    InfoRow(std::string label, TextFn fn) : Row(std::move(label)), fn(std::move(fn)) {}
    bool selectable() const override { return false; }
    std::string value() const override { return fn ? fn() : std::string(); }

  private:
    TextFn fn;
};

class ToggleRow : public Row
{
  public:
    ToggleRow(std::string label, std::function<bool()> get, std::function<void(bool)> set)
      : Row(std::move(label)), get(std::move(get)), set(std::move(set))
    {
    }
    std::string value() const override { return get() ? "on" : "off"; }
    bool adjustable() const override { return true; }
    bool adjust(int, bool, Menu&) override
    {
        set(!get());
        return true;
    }
    bool activate(Menu& m) override { return adjust(1, false, m); }

  private:
    std::function<bool()> get;
    std::function<void(bool)> set;
};

class ChoiceRow : public Row
{
  public:
    ChoiceRow(std::string label, std::function<std::vector<std::string>()> options, std::function<int()> get,
              std::function<void(int)> set)
      : Row(std::move(label)), options(std::move(options)), get(std::move(get)), set(std::move(set))
    {
    }
    std::string value() const override
    {
        const std::vector<std::string> o = options();
        const int i = get();
        return i >= 0 && i < static_cast<int>(o.size()) ? o[i] : std::string("-");
    }
    bool adjustable() const override { return true; }
    bool adjust(int dir, bool, Menu&) override
    {
        const int n = static_cast<int>(options().size());
        if (n == 0)
            return true;
        const int i = get();
        const int next = i < 0 ? 0 : std::clamp(i + dir, 0, n - 1);
        if (next != i)
            set(next);
        return true;
    }
    bool activate(Menu& m) override
    {
        auto setter = set;
        m.pickOne(label, options(), get(), [setter](int i) { setter(i); });
        return true;
    }

  private:
    std::function<std::vector<std::string>()> options;
    std::function<int()> get;
    std::function<void(int)> set;
};

class MultiChoiceRow : public Row
{
  public:
    MultiChoiceRow(std::string label, std::function<std::vector<std::string>()> options,
                   std::function<std::vector<bool>()> get, std::function<void(const std::vector<bool>&)> set)
      : Row(std::move(label)), options(std::move(options)), get(std::move(get)), set(std::move(set))
    {
    }
    std::string value() const override
    {
        const std::vector<std::string> o = options();
        const std::vector<bool> on = get();
        std::string s;
        for (size_t i = 0; i < o.size() && i < on.size(); ++i)
            if (on[i])
                s += (s.empty() ? "" : ", ") + o[i];
        return s.empty() ? "none" : s;
    }
    bool activate(Menu& m) override
    {
        m.pickMany(label, options(), get(), set);
        return true;
    }

  private:
    std::function<std::vector<std::string>()> options;
    std::function<std::vector<bool>()> get;
    std::function<void(const std::vector<bool>&)> set;
};

class NumberRow : public Row
{
  public:
    NumberRow(std::string label, int min, int max, int step, std::function<int()> get, std::function<void(int)> set,
              std::string unit, std::function<std::string(int)> format)
      : Row(std::move(label)), lo(min), hi(max), step(std::max(1, step)), get(std::move(get)), set(std::move(set)),
        unit(std::move(unit)), format(std::move(format))
    {
    }
    std::string value() const override
    {
        const int v = get();
        return format ? format(v) : std::to_string(v) + unit;
    }
    bool adjustable() const override { return true; }
    bool adjust(int dir, bool big, Menu&) override
    {
        const int v = get();
        int next = v + dir * step * (big ? 10 : 1);
        if (dir > 0 && v % step != 0)
            next = (v / step + 1) * step; // snap to the grid
        next = std::clamp(next, lo, hi);
        if (next != v)
            set(next);
        return true;
    }
    bool activate(Menu& m) override
    {
        const int lo_ = lo, hi_ = hi;
        auto setter = set;
        m.editText(label + " (" + std::to_string(lo) + ".." + std::to_string(hi) + unit + ")", std::to_string(get()),
                   [lo_, hi_, setter](const std::string& t, std::string& error) {
                       char* end = nullptr;
                       const long v = std::strtol(t.c_str(), &end, 10);
                       if (t.empty() || end == t.c_str() || *end != 0)
                       {
                           error = "not a number";
                           return false;
                       }
                       if (v < lo_ || v > hi_)
                       {
                           error = "out of range " + std::to_string(lo_) + ".." + std::to_string(hi_);
                           return false;
                       }
                       setter(static_cast<int>(v));
                       return true;
                   },
                   "-0123456789");
        return true;
    }

  private:
    int lo, hi, step;
    std::function<int()> get;
    std::function<void(int)> set;
    std::string unit;
    std::function<std::string(int)> format;
};

class TextRow : public Row
{
  public:
    TextRow(std::string label, std::function<std::string()> get,
            std::function<bool(const std::string&, std::string&)> set)
      : Row(std::move(label)), get(std::move(get)), set(std::move(set))
    {
    }
    std::string value() const override { return get(); }
    bool activate(Menu& m) override
    {
        m.editText(label, get(), set);
        return true;
    }

  private:
    std::function<std::string()> get;
    std::function<bool(const std::string&, std::string&)> set;
};

class ActionRow : public Row
{
  public:
    ActionRow(std::string label, std::function<void(Menu&)> fn) : Row(std::move(label)), fn(std::move(fn)) {}
    bool activate(Menu& m) override
    {
        if (fn)
            fn(m);
        return true;
    }

  private:
    std::function<void(Menu&)> fn;
};
} // namespace

// ================================================================ page

Row& Page::add(std::unique_ptr<Row> row)
{
    rowList.push_back(std::move(row));
    return *rowList.back();
}

Row& Page::heading(std::string text) { return add(std::make_unique<HeadingRow>(std::move(text))); }

Row& Page::info(std::string label, Row::TextFn value)
{
    return add(std::make_unique<InfoRow>(std::move(label), std::move(value)));
}

Row& Page::toggle(std::string label, std::function<bool()> get, std::function<void(bool)> set)
{
    return add(std::make_unique<ToggleRow>(std::move(label), std::move(get), std::move(set)));
}

Row& Page::choice(std::string label, std::function<std::vector<std::string>()> options, std::function<int()> get,
                  std::function<void(int)> set)
{
    return add(std::make_unique<ChoiceRow>(std::move(label), std::move(options), std::move(get), std::move(set)));
}

Row& Page::multiChoice(std::string label, std::function<std::vector<std::string>()> options,
                       std::function<std::vector<bool>()> get, std::function<void(const std::vector<bool>&)> set)
{
    return add(std::make_unique<MultiChoiceRow>(std::move(label), std::move(options), std::move(get), std::move(set)));
}

Row& Page::number(std::string label, int min, int max, int step, std::function<int()> get,
                  std::function<void(int)> set, std::string unit, std::function<std::string(int)> format)
{
    return add(std::make_unique<NumberRow>(std::move(label), min, max, step, std::move(get), std::move(set),
                                           std::move(unit), std::move(format)));
}

Row& Page::text(std::string label, std::function<std::string()> get,
                std::function<bool(const std::string&, std::string& error)> set)
{
    return add(std::make_unique<TextRow>(std::move(label), std::move(get), std::move(set)));
}

Row& Page::action(std::string label, std::function<void(Menu&)> fn)
{
    return add(std::make_unique<ActionRow>(std::move(label), std::move(fn)));
}

void Page::clear() { rowList.clear(); }

void Page::select(int i)
{
    const int n = static_cast<int>(rowList.size());
    if (n == 0)
    {
        cursor = -1;
        return;
    }
    i = std::clamp(i, 0, n - 1);
    for (int j = i; j < n; ++j)
        if (rowList[j]->selectable())
        {
            cursor = j;
            return;
        }
    for (int j = i - 1; j >= 0; --j)
        if (rowList[j]->selectable())
        {
            cursor = j;
            return;
        }
    cursor = -1;
}

// ================================================================ dialogs

} // namespace menu
} // namespace polypi
