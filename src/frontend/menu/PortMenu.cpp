// The port settings menu: pages, cursor, keys, dialogs stack, drawing. Rows: PortMenuWidgets.cpp,
// dialogs: PortMenuDialogs.cpp.
#include "frontend/menu/PortMenu.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace polypi
{
namespace menu
{

// ================================================================ menu

Menu::Menu() = default;
Menu::~Menu() = default;

void Menu::addPage(std::unique_ptr<Page> p)
{
    pages.push_back(std::move(p));
    ++changes;
}

Page* Menu::page(const std::string& title)
{
    for (auto& p : pages)
        if (p->title() == title)
            return p.get();
    return nullptr;
}

Page* Menu::currentPage()
{
    return current >= 0 && current < static_cast<int>(pages.size()) ? pages[current].get() : nullptr;
}

void Menu::rebuild(Page& p)
{
    p.dirty = false;
    const int keep = p.cursor;
    p.clear();
    p.cursor = -1; // build() may place it (e.g. on the folder it came from)
    p.build(*this);
    p.select(p.cursor >= 0 ? p.cursor : (keep < 0 ? 0 : keep));
    ++changes;
}

void Menu::showPage(int index)
{
    if (pages.empty())
        return;
    const int n = static_cast<int>(pages.size());
    current = ((index % n) + n) % n;
    status.clear();
    Page& p = *pages[current];
    p.invalidate();
    p.onShow(*this);
    rebuild(p);
}

void Menu::openMenu()
{
    if (open)
        return;
    open = true;
    status.clear();
    showPage(current);
    ++changes;
}

void Menu::closeMenu()
{
    if (!open)
        return;
    dialogs.clear();
    open = false;
    updateTextInput();
    ++changes;
}

void Menu::closeDialog()
{
    if (!dialogs.empty())
        dialogs.pop_back();
    updateTextInput();
    ++changes;
}

void Menu::closeDialog(Dialog* which)
{
    for (auto it = dialogs.begin(); it != dialogs.end(); ++it)
        if (it->get() == which)
        {
            dialogs.erase(it);
            break;
        }
    updateTextInput();
    ++changes;
}

void Menu::setStatus(std::string text, bool error)
{
    status = std::move(text);
    statusError = error;
    ++changes;
}

void Menu::updateTextInput()
{
    const bool want = open && !dialogs.empty() && dialogs.back()->wantsText();
    if (want == textInputOn || window == nullptr)
        return;
    textInputOn = want;
    if (want)
        SDL_StartTextInput(window);
    else
        SDL_StopTextInput(window);
}

bool Menu::handleEvent(const SDL_Event& e)
{
    if (!open)
        return false;
    switch (e.type)
    {
    case SDL_EVENT_KEY_DOWN:
    {
        if (!e.key.repeat && isCloseKey && isCloseKey(e.key))
        {
            closeMenu();
            return true;
        }
        key(keyFromEvent(e.key));
        return true;
    }
    case SDL_EVENT_KEY_UP: return true;
    case SDL_EVENT_TEXT_INPUT:
        if (!dialogs.empty() && dialogs.back()->wantsText() && e.text.text != nullptr)
            dialogs.back()->textInput(e.text.text, *this);
        return true;
    default: return false;
    }
}

void Menu::moveCursor(Page& p, int delta)
{
    const int n = static_cast<int>(p.rows().size());
    if (n == 0)
        return;
    int i = p.cursor < 0 ? 0 : p.cursor;
    const int dir = delta > 0 ? 1 : -1;
    int steps = std::abs(delta);
    int last = i;
    while (steps > 0)
    {
        i += dir;
        if (i < 0 || i >= n)
            break;
        if (p.rows()[i]->selectable())
        {
            last = i;
            --steps;
        }
    }
    if (last == p.cursor && (i < 0 || i >= n) && std::abs(delta) == 1)
    {
        // Past the end: wrap around (single steps only).
        p.select(dir > 0 ? 0 : n - 1);
        if (dir < 0)
        {
            for (int j = n - 1; j >= 0; --j)
                if (p.rows()[j]->selectable())
                {
                    p.cursor = j;
                    break;
                }
        }
    }
    else
        p.cursor = last;
    ++changes;
}

void Menu::key(const Key& k)
{
    if (!dialogs.empty())
    {
        dialogs.back()->key(k, *this);
        return;
    }
    Page* p = currentPage();
    if (p == nullptr)
    {
        if (k.code == Key::kEscape)
            closeMenu();
        return;
    }
    if (p->dirty)
        rebuild(*p);
    const bool hadStatus = !status.empty();
    status.clear();
    if (hadStatus)
        ++changes;
    if (p->handleKey(k, *this))
    {
        ++changes;
        return;
    }
    Row* row = p->cursor >= 0 && p->cursor < static_cast<int>(p->rows().size()) ? p->rows()[p->cursor].get() : nullptr;
    switch (k.code)
    {
    case Key::kTab: showPage(current + (k.shift ? -1 : 1)); return;
    case Key::kEscape: closeMenu(); return;
    case Key::kUp: moveCursor(*p, -1); return;
    case Key::kDown: moveCursor(*p, 1); return;
    case Key::kPageUp: moveCursor(*p, -std::max(1, visibleRows - 1)); return;
    case Key::kPageDown: moveCursor(*p, std::max(1, visibleRows - 1)); return;
    case Key::kHome: p->select(0); ++changes; return;
    case Key::kEnd: moveCursor(*p, static_cast<int>(p->rows().size())); return;
    case Key::kLeft:
    case Key::kRight:
        if (k.ctrl)
        {
            showPage(current + (k.code == Key::kLeft ? -1 : 1));
            return;
        }
        if (row != nullptr && row->isEnabled() && row->adjust(k.code == Key::kLeft ? -1 : 1, k.shift, *this))
            ++changes;
        return;
    case Key::kEnter:
        if (row != nullptr && row->isEnabled() && row->activate(*this))
            ++changes;
        return;
    default:
        // Digits 1..9 jump to a page.
        if (k.scancode >= SDL_SCANCODE_1 && k.scancode <= SDL_SCANCODE_9 && !k.ctrl && !k.alt)
        {
            const int i = k.scancode - SDL_SCANCODE_1;
            if (i < static_cast<int>(pages.size()))
                showPage(i);
        }
        return;
    }
}

void Menu::update(uint32_t nowMs)
{
    if (!open)
        return;
    if (Page* p = currentPage())
    {
        p->update(*this, nowMs);
        if (p->dirty)
            rebuild(*p);
    }
}

void Menu::draw(SDL_Renderer* r, const FrameLayout& layout)
{
    if (!open)
        return;
    Page* page = currentPage();
    if (page != nullptr && page->dirty)
        rebuild(*page);

    const SDL_FRect& f = layout.frame;
    Painter p(r, f.h >= 900 ? 2 : 1);
    const float s = static_cast<float>(p.scale());
    const SDL_FRect panel{ std::floor(f.x + f.w * 0.04f), std::floor(f.y + f.h * 0.04f), std::floor(f.w * 0.92f),
                           std::floor(f.h * 0.92f) };
    p.fill(panel, Painter::kPanel, Painter::kPanelAlpha);
    p.outline(panel, Painter::kAccent);

    const float pad = 10.0f * s;
    const float lh = p.lineH();
    float y = panel.y + pad;
    p.text(panel.x + pad, y, "PolyPI settings", Painter::kTitle);
    const std::string closeHint = "F12/Esc close";
    p.text(panel.x + panel.w - pad - closeHint.size() * p.charW(), y, closeHint, Painter::kDim);
    y += lh * 1.4f;

    // Tabs.
    float x = panel.x + pad;
    for (size_t i = 0; i < pages.size(); ++i)
    {
        const std::string t = std::to_string(i + 1) + " " + pages[i]->title();
        const SDL_FRect box{ x, y - 3 * s, (t.size() + 2) * p.charW(), lh + 2 * s };
        if (static_cast<int>(i) == current)
        {
            p.fill(box, Painter::kAccent);
            p.text(x + p.charW(), y, t, Painter::kOnAccent);
        }
        else
        {
            p.outline(box, { 70, 70, 70 });
            p.text(x + p.charW(), y, t, Painter::kDim);
        }
        x += box.w + p.charW();
    }
    y += lh * 1.2f;
    p.fill({ panel.x + pad, y, panel.w - 2 * pad, s }, Painter::kAccent);
    y += lh * 0.8f;

    // Footer: row help, status, keys.
    const float footerH = lh * 3.6f;
    const float listTop = y;
    const float listBottom = panel.y + panel.h - pad - footerH;
    const float rowH = std::floor(lh * 1.25f);
    visibleRows = std::max(1, static_cast<int>((listBottom - listTop) / rowH));

    if (page != nullptr)
    {
        auto& rows = page->rows();
        const int n = static_cast<int>(rows.size());
        if (page->cursor >= 0)
        {
            if (page->cursor < page->scroll)
                page->scroll = page->cursor;
            if (page->cursor >= page->scroll + visibleRows)
                page->scroll = page->cursor - visibleRows + 1;
            // Show the headings above the first selectable row of a section (a page heading and a
            // section heading may follow each other).
            if (page->scroll > 0 && page->scroll == page->cursor)
                while (page->scroll > 0 && page->cursor - page->scroll + 1 < visibleRows &&
                       rows[page->scroll - 1]->isHeading())
                    --page->scroll;
        }
        page->scroll = std::clamp(page->scroll, 0, std::max(0, n - visibleRows));

        size_t labelChars = 10;
        for (const auto& row : rows)
            if (!row->isHeading() && !row->value().empty())
                labelChars = std::max(labelChars, row->label.size() + 2);
        const float inner = panel.w - 2 * pad;
        labelChars = std::min(labelChars, p.fit(inner * 0.42f));
        const float labelX = panel.x + pad + p.charW();
        const float valueX = labelX + labelChars * p.charW();
        float ry = listTop;
        for (int i = page->scroll; i < n && i < page->scroll + visibleRows; ++i)
        {
            Row& row = *rows[i];
            const float ty = ry + std::floor((rowH - p.charW()) / 2);
            if (row.isHeading())
            {
                p.text(panel.x + pad, ty, clipRight(row.label, p.fit(inner)), Painter::kTitle);
                ry += rowH;
                continue;
            }
            const bool sel = i == page->cursor;
            const bool en = row.isEnabled();
            if (sel)
                p.fill({ panel.x + pad, ry, inner, rowH - s }, en ? Painter::kAccent : Painter::kFaint);
            const Painter::Rgb labelInk = sel ? Painter::kOnAccent : (en ? Painter::kInk : Painter::kFaint);
            const Painter::Rgb valueInk = sel ? Painter::kOnAccent : (en ? Painter::kInk : Painter::kFaint);
            const Painter::Rgb noteInk = sel ? Painter::Rgb{ 70, 40, 0 } : Painter::kDim;
            std::string value = row.value();
            if (value.empty())
            {
                p.text(labelX, ty, clipRight(row.label, p.fit(panel.x + panel.w - pad - labelX)), labelInk);
            }
            else
            {
                p.text(labelX, ty, clipRight(row.label, labelChars - 1), labelInk);
                const bool arrows = row.adjustable() && en;
                const size_t room = p.fit(panel.x + panel.w - pad - valueX) - 1;
                std::string note = row.note ? row.note() : std::string();
                // Long values (paths) keep their end.
                const size_t valueRoom = room > note.size() + 6 ? room - (note.empty() ? 0 : note.size() + 2) - 4 : room;
                value = clipLeft(value, valueRoom);
                const std::string shown = arrows ? "< " + value + " >" : value;
                p.text(valueX, ty, shown, valueInk);
                if (!note.empty() && shown.size() + 2 + note.size() <= room)
                    p.text(valueX + (shown.size() + 2) * p.charW(), ty, note, noteInk);
            }
            ry += rowH;
        }
        if (page->scroll > 0)
            p.text(panel.x + panel.w - pad - p.charW(), listTop, "^", Painter::kDim);
        if (page->scroll + visibleRows < n)
            p.text(panel.x + panel.w - pad - p.charW(), listBottom - rowH, "v", Painter::kDim);
        if (n == 0)
            p.text(labelX, listTop, "(empty)", Painter::kFaint);
    }

    // Footer.
    float fy = listBottom + lh * 0.5f;
    p.fill({ panel.x + pad, fy - lh * 0.3f, panel.w - 2 * pad, s }, { 70, 70, 70 });
    const size_t footChars = p.fit(panel.w - 2 * pad);
    if (!status.empty())
        p.text(panel.x + pad, fy, clipRight(status, footChars), statusError ? Painter::kError : Painter::kTitle);
    else if (page != nullptr && page->cursor >= 0 && !page->rows()[page->cursor]->help.empty())
        p.text(panel.x + pad, fy, clipRight(page->rows()[page->cursor]->help, footChars), Painter::kDim);
    fy += lh * 1.3f;
    std::string keys = "Up/Down select   Enter open/change";
    if (page != nullptr && page->cursor >= 0 && page->rows()[page->cursor]->adjustable())
        keys = "Up/Down select   Left/Right change   Enter list/edit";
    keys += "   Tab page";
    p.text(panel.x + pad, fy, clipRight(keys, footChars), Painter::kDim);

    for (auto& d : dialogs)
        d->draw(p, panel);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
}

} // namespace menu
} // namespace polypi
