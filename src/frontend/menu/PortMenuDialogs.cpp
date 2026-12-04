// Port menu dialogs (confirm, message, text input, pick one/many) and the Menu calls that open them.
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

// Splits text into lines of at most width characters (at spaces when possible; '\n' breaks).
std::vector<std::string> wrap(const std::string& text, size_t width)
{
    std::vector<std::string> out;
    width = std::max<size_t>(width, 8);
    size_t start = 0;
    while (start <= text.size())
    {
        size_t nl = text.find('\n', start);
        std::string para = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        while (para.size() > width)
        {
            size_t cut = para.rfind(' ', width);
            if (cut == std::string::npos || cut < width / 3)
                cut = width;
            out.push_back(para.substr(0, cut));
            para = para.substr(cut + (cut < para.size() && para[cut] == ' ' ? 1 : 0));
        }
        out.push_back(para);
        if (nl == std::string::npos)
            break;
        start = nl + 1;
    }
    return out;
}

bool printable(const std::string& s)
{
    return !s.empty() && static_cast<unsigned char>(s[0]) >= 0x20 && s[0] != 0x7f;
}

// Box in the middle of the panel; height from the number of lines.
SDL_FRect dialogBox(const Painter& p, const SDL_FRect& panel, int lines, float widthPart = 0.72f)
{
    const float w = std::floor(panel.w * widthPart);
    const float h = std::floor(lines * p.lineH() + 4 * p.lineH() / 2);
    return { panel.x + std::floor((panel.w - w) / 2), panel.y + std::floor((panel.h - h) / 2.5f), w, h };
}

void dialogFrame(const Painter& p, const SDL_FRect& box, const std::string& title)
{
    p.fill(box, Painter::kPanel, 250);
    p.outline(box, Painter::kAccent);
    const float pad = p.lineH();
    p.text(box.x + pad, box.y + pad * 0.75f, clipRight(title, p.fit(box.w - 2 * pad)), Painter::kTitle);
}

void buttons(const Painter& p, float x, float y, const std::vector<std::string>& labels, int focus)
{
    for (size_t i = 0; i < labels.size(); ++i)
    {
        const std::string t = " " + labels[i] + " ";
        const SDL_FRect b{ x - p.scale() * 2.0f, y - p.scale() * 2.0f, t.size() * p.charW() + 4.0f * p.scale(),
                           p.lineH() };
        if (static_cast<int>(i) == focus)
        {
            p.fill(b, Painter::kAccent);
            p.text(x, y, t, Painter::kOnAccent);
        }
        else
        {
            p.outline(b, Painter::kFaint);
            p.text(x, y, t, Painter::kDim);
        }
        x += b.w + 2 * p.charW();
    }
}

class ConfirmDialog : public Dialog
{
  public:
    ConfirmDialog(std::string title, std::string text, std::function<void()> onYes, std::string yes, std::string no)
      : title(std::move(title)), body(std::move(text)), onYes(std::move(onYes)), yes(std::move(yes)), no(std::move(no))
    {
    }
    void key(const Key& k, Menu& m) override
    {
        switch (k.code)
        {
        case Key::kLeft:
        case Key::kRight:
        case Key::kTab: focus = 1 - focus; m.touch(); break;
        case Key::kEscape: m.closeDialog(); break;
        case Key::kEnter:
        {
            auto fn = onYes;
            const bool accepted = focus == 0;
            m.closeDialog(); // this object is gone after this line
            if (accepted && fn)
                fn();
            break;
        }
        default: break;
        }
    }
    void draw(Painter& p, const SDL_FRect& panel) override
    {
        const float pad = p.lineH();
        const float w = std::floor(panel.w * 0.72f);
        const std::vector<std::string> lines = wrap(body, p.fit(w - 2 * pad));
        const SDL_FRect box = dialogBox(p, panel, static_cast<int>(lines.size()) + 3);
        dialogFrame(p, box, title);
        float y = box.y + pad * 2.25f;
        for (const std::string& l : lines)
        {
            p.text(box.x + pad, y, l, Painter::kInk);
            y += p.lineH();
        }
        buttons(p, box.x + pad, y + p.lineH() * 0.75f, { yes, no }, focus);
    }

  private:
    std::string title, body;
    std::function<void()> onYes;
    std::string yes, no;
    int focus = 0;
};

class TextDialog : public Dialog
{
  public:
    TextDialog(std::string title, std::string initial, std::function<bool(const std::string&, std::string&)> onOk,
               std::string allowed)
      : title(std::move(title)), value(std::move(initial)), onOk(std::move(onOk)), allowed(std::move(allowed))
    {
        cursor = value.size();
    }
    bool wantsText() const override { return true; }
    void textInput(const char* utf8, Menu& m) override
    {
        std::string t = utf8;
        if (!printable(t))
            return;
        if (!allowed.empty())
        {
            std::string kept;
            for (char c : t)
                if (allowed.find(c) != std::string::npos)
                    kept += c;
            t = kept;
        }
        value.insert(cursor, t);
        cursor += t.size();
        error.clear();
        m.touch();
    }
    void key(const Key& k, Menu& m) override
    {
        auto prevChar = [this](size_t at) {
            size_t i = at - 1;
            while (i > 0 && (static_cast<unsigned char>(value[i]) & 0xC0) == 0x80)
                --i;
            return i;
        };
        auto nextChar = [this](size_t at) {
            size_t i = at + 1;
            while (i < value.size() && (static_cast<unsigned char>(value[i]) & 0xC0) == 0x80)
                ++i;
            return i;
        };
        switch (k.code)
        {
        case Key::kEscape: m.closeDialog(); return;
        case Key::kEnter:
        {
            std::string why;
            auto fn = onOk;
            const std::string v = value;
            // The callback may open another dialog: close this one first, reopen on error.
            if (fn && !fn(v, why))
            {
                error = why.empty() ? "not accepted" : why;
                m.touch();
                return;
            }
            m.closeDialog(this);
            return;
        }
        case Key::kBackspace:
            if (k.ctrl)
            {
                value.erase(0, cursor);
                cursor = 0;
            }
            else if (cursor > 0)
            {
                const size_t i = prevChar(cursor);
                value.erase(i, cursor - i);
                cursor = i;
            }
            break;
        case Key::kDelete:
            if (cursor < value.size())
                value.erase(cursor, nextChar(cursor) - cursor);
            break;
        case Key::kLeft:
            if (cursor > 0)
                cursor = prevChar(cursor);
            break;
        case Key::kRight:
            if (cursor < value.size())
                cursor = nextChar(cursor);
            break;
        case Key::kHome: cursor = 0; break;
        case Key::kEnd: cursor = value.size(); break;
        default: return;
        }
        error.clear();
        m.touch();
    }
    void draw(Painter& p, const SDL_FRect& panel) override
    {
        const float pad = p.lineH();
        const SDL_FRect box = dialogBox(p, panel, 5);
        dialogFrame(p, box, title);
        const SDL_FRect field{ box.x + pad, box.y + pad * 2.25f - p.scale() * 3.0f, box.w - 2 * pad,
                               p.lineH() + p.scale() * 2.0f };
        p.fill(field, { 30, 30, 30 });
        p.outline(field, Painter::kAccent);
        const size_t room = std::max<size_t>(4, p.fit(field.w) - 2);
        // Horizontal scroll that keeps the cursor visible (byte positions: the debug font is ASCII).
        size_t first = 0;
        if (cursor > room - 1)
            first = cursor - (room - 1);
        const std::string shown = value.substr(first, room);
        const float tx = field.x + p.charW() / 2, ty = field.y + p.scale() * 3.0f;
        p.text(tx, ty, shown, Painter::kInk);
        const SDL_FRect caret{ tx + (cursor - first) * p.charW(), ty - p.scale(), static_cast<float>(p.scale() * 2),
                               p.charW() + 2.0f * p.scale() };
        p.fill(caret, Painter::kAccent);
        float y = field.y + field.h + p.lineH() * 0.6f;
        if (!error.empty())
            p.text(box.x + pad, y, clipRight(error, p.fit(box.w - 2 * pad)), Painter::kError);
        y += p.lineH() * 1.2f;
        p.text(box.x + pad, y, "Enter OK   Esc cancel   Ctrl+Bksp clear", Painter::kDim);
    }

  private:
    std::string title;
    std::string value;
    size_t cursor = 0;
    std::function<bool(const std::string&, std::string&)> onOk;
    std::string allowed;
    std::string error;
};

class PickDialog : public Dialog
{
  public:
    PickDialog(std::string title, std::vector<std::string> options, int current, std::function<void(int)> onPick)
      : title(std::move(title)), options(std::move(options)), onPick(std::move(onPick))
    {
        sel = std::clamp(current, 0, std::max(0, static_cast<int>(this->options.size()) - 1));
    }
    PickDialog(std::string title, std::vector<std::string> options, std::vector<bool> current,
               std::function<void(const std::vector<bool>&)> onDone)
      : title(std::move(title)), options(std::move(options)), checked(std::move(current)), onDone(std::move(onDone)),
        multi(true)
    {
        checked.resize(this->options.size(), false);
    }
    void key(const Key& k, Menu& m) override
    {
        const int n = static_cast<int>(options.size());
        switch (k.code)
        {
        case Key::kUp: sel = std::max(0, sel - 1); break;
        case Key::kDown: sel = std::min(n - 1, sel + 1); break;
        case Key::kPageUp: sel = std::max(0, sel - shown); break;
        case Key::kPageDown: sel = std::min(n - 1, sel + shown); break;
        case Key::kHome: sel = 0; break;
        case Key::kEnd: sel = n - 1; break;
        case Key::kEscape: m.closeDialog(); return;
        case Key::kLeft:
        case Key::kRight:
            if (multi && sel >= 0 && sel < n)
                checked[sel] = !checked[sel];
            break;
        case Key::kEnter:
            if (multi)
            {
                auto fn = onDone;
                const std::vector<bool> v = checked;
                m.closeDialog();
                if (fn)
                    fn(v);
            }
            else if (sel >= 0 && sel < n)
            {
                auto fn = onPick;
                const int v = sel;
                m.closeDialog();
                if (fn)
                    fn(v);
            }
            return;
        default:
            if (multi && k.scancode == SDL_SCANCODE_SPACE && sel >= 0 && sel < n)
                checked[sel] = !checked[sel];
            else
                return;
        }
        m.touch();
    }
    void draw(Painter& p, const SDL_FRect& panel) override
    {
        const float pad = p.lineH();
        const int maxRows = std::max(3, static_cast<int>((panel.h * 0.7f) / p.lineH()) - 4);
        shown = std::min(maxRows, std::max(1, static_cast<int>(options.size())));
        const SDL_FRect box = dialogBox(p, panel, shown + 3, 0.6f);
        dialogFrame(p, box, title);
        if (sel < top)
            top = sel;
        if (sel >= top + shown)
            top = sel - shown + 1;
        float y = box.y + pad * 2.25f;
        const size_t room = p.fit(box.w - 2 * pad) - 1;
        for (int i = top; i < top + shown && i < static_cast<int>(options.size()); ++i)
        {
            std::string t = multi ? std::string(checked[i] ? "[x] " : "[ ] ") + options[i] : options[i];
            t = clipRight(t, room);
            if (i == sel)
            {
                p.fill({ box.x + pad / 2, y - p.scale() * 2.0f, box.w - pad, p.lineH() }, Painter::kAccent);
                p.text(box.x + pad, y, t, Painter::kOnAccent);
            }
            else
                p.text(box.x + pad, y, t, Painter::kInk);
            y += p.lineH();
        }
        if (top > 0)
            p.text(box.x + box.w - pad * 1.5f, box.y + pad * 2.25f, "^", Painter::kDim);
        if (top + shown < static_cast<int>(options.size()))
            p.text(box.x + box.w - pad * 1.5f, y - p.lineH(), "v", Painter::kDim);
        p.text(box.x + pad, y + p.lineH() * 0.4f,
               multi ? "Space toggles   Enter OK   Esc cancel" : "Enter choose   Esc cancel", Painter::kDim);
    }

  private:
    std::string title;
    std::vector<std::string> options;
    int sel = 0;
    int top = 0;
    int shown = 1;
    std::function<void(int)> onPick;
    std::vector<bool> checked;
    std::function<void(const std::vector<bool>&)> onDone;
    bool multi = false;
};

class MessageDialog : public Dialog
{
  public:
    MessageDialog(std::string title, std::string text) : title(std::move(title)), body(std::move(text)) {}
    void key(const Key& k, Menu& m) override
    {
        if (k.code == Key::kEnter || k.code == Key::kEscape)
            m.closeDialog();
    }
    void draw(Painter& p, const SDL_FRect& panel) override
    {
        const float pad = p.lineH();
        const std::vector<std::string> lines = wrap(body, p.fit(std::floor(panel.w * 0.72f) - 2 * pad));
        const SDL_FRect box = dialogBox(p, panel, static_cast<int>(lines.size()) + 3);
        dialogFrame(p, box, title);
        float y = box.y + pad * 2.25f;
        for (const std::string& l : lines)
        {
            p.text(box.x + pad, y, l, Painter::kInk);
            y += p.lineH();
        }
        buttons(p, box.x + pad, y + p.lineH() * 0.75f, { "OK" }, 0);
    }

  private:
    std::string title, body;
};
} // namespace

void Menu::confirm(std::string title, std::string text, std::function<void()> onYes, std::string yes, std::string no)
{
    dialogs.push_back(std::make_unique<ConfirmDialog>(std::move(title), std::move(text), std::move(onYes),
                                                      std::move(yes), std::move(no)));
    updateTextInput();
    ++changes;
}

void Menu::message(std::string title, std::string text)
{
    dialogs.push_back(std::make_unique<MessageDialog>(std::move(title), std::move(text)));
    updateTextInput();
    ++changes;
}

void Menu::editText(std::string title, std::string initial,
                    std::function<bool(const std::string&, std::string& error)> onOk, std::string allowed)
{
    dialogs.push_back(std::make_unique<TextDialog>(std::move(title), std::move(initial), std::move(onOk),
                                                   std::move(allowed)));
    updateTextInput();
    ++changes;
}

void Menu::pickOne(std::string title, std::vector<std::string> options, int current_,
                   std::function<void(int)> onPick)
{
    dialogs.push_back(std::make_unique<PickDialog>(std::move(title), std::move(options), current_, std::move(onPick)));
    updateTextInput();
    ++changes;
}

void Menu::pickMany(std::string title, std::vector<std::string> options, std::vector<bool> current_,
                    std::function<void(const std::vector<bool>&)> onDone)
{
    dialogs.push_back(
      std::make_unique<PickDialog>(std::move(title), std::move(options), std::move(current_), std::move(onDone)));
    updateTextInput();
    ++changes;
}

} // namespace menu
} // namespace polypi
