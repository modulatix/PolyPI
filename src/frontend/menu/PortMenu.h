// The port settings menu: a keyboard-only overlay over the tracker screen, opened with F12.
// While it is open no key reaches the tracker (the firmware keeps running: audio, screen).
//
// Framework, for the port's own pages (SD card, screen, sound, pads; MIDI):
//
//   class MyPage : public menu::Page {
//     public:
//       MyPage() : Page("MIDI") {}
//       void build(menu::Menu& m) override {           // (re)creates the rows
//           heading("Devices");
//           for (Device& d : devices)
//               toggle(d.name, [&d] { return d.enabled; }, [&d](bool on) { d.enabled = on; save(); })
//                 .withNote([&d] { return d.connected ? "" : "not connected"; });
//           choice("Clock master", optionsFn, getIndexFn, setIndexFn);
//           action("Panic", [](menu::Menu& m) { m.confirm("Panic", "All notes off?", [] { ... }); });
//       }
//       void update(menu::Menu& m, uint32_t nowMs) override { if (hotplugged) invalidate(); }
//   };
//   portMenu.addPage(std::make_unique<MyPage>());
//
// Rows: heading, info (read-only), toggle, choice (one of a list; Left/Right or Enter -> list),
// multiChoice (a set: Enter -> check list), number (Left/Right +-step, Enter -> typed), text
// (Enter -> line editor), action (Enter -> callback). Setters apply and save at once; text/number
// editors and lists confirm with Enter and cancel with Esc. Dialogs: confirm, message, editText,
// pickOne, pickMany. A page may take keys first (handleKey) and change its rows at any time
// (invalidate() -> build() again before the next draw; the cursor stays on the same row index).
//
// Keys: Up/Down (PgUp/PgDn/Home/End) move, Left/Right change, Enter activates, Tab / Shift+Tab
// (or Ctrl+Left/Right) switch pages, Esc or F12 close (Esc cancels an open dialog first).
//
// SDL is used only for events, text input and drawing (debug font, palette of the F1 help).
#pragma once

#include "frontend/SdlVideo.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace polypi
{
namespace menu
{

class Menu;

// A key as the menu sees it (from SDL_EVENT_KEY_DOWN; auto-repeat included).
struct Key
{
    enum Code
    {
        kOther,
        kUp,
        kDown,
        kLeft,
        kRight,
        kEnter,
        kBackspace,
        kDelete,
        kEscape,
        kTab,
        kHome,
        kEnd,
        kPageUp,
        kPageDown,
    };
    Code code = kOther;
    uint16_t scancode = 0;
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
};
Key keyFromEvent(const SDL_KeyboardEvent& e);

// One line of a page. Created by the Page helpers (heading, toggle, choice...); the builder-style
// with*() calls return the row so options can be chained.
class Row
{
  public:
    using TextFn = std::function<std::string()>;

    explicit Row(std::string label) : label(std::move(label)) {}
    virtual ~Row() = default;

    std::string label;
    std::string help;  // shown under the list while the row is selected
    TextFn note;       // dim text after the value ("after restart", "not connected"...)
    std::function<bool()> enabled; // disabled rows are drawn dim and ignore keys

    Row& withHelp(std::string text) { help = std::move(text); return *this; }
    Row& withNote(TextFn fn) { note = std::move(fn); return *this; }
    Row& withEnabled(std::function<bool()> fn) { enabled = std::move(fn); return *this; }

    virtual bool selectable() const { return true; }
    virtual bool isHeading() const { return false; }
    // Text of the value column (empty: none).
    virtual std::string value() const { return {}; }
    // Shown as "< value >": Left/Right change it.
    virtual bool adjustable() const { return false; }
    // Left (-1) / Right (+1); big: with Shift. True if handled.
    virtual bool adjust(int /*dir*/, bool /*big*/, Menu&) { return false; }
    // Enter. True if handled.
    virtual bool activate(Menu&) { return false; }
    bool isEnabled() const { return !enabled || enabled(); }
};

// A tab of the menu.
class Page
{
  public:
    explicit Page(std::string title) : pageTitle(std::move(title)) {}
    virtual ~Page() = default;

    const std::string& title() const { return pageTitle; }

    // (Re)creates the rows: on first show and after invalidate(). Call clear() is done for you.
    virtual void build(Menu&) {}
    // The page became visible (menu opened on it, or switched to).
    virtual void onShow(Menu&) {}
    // Every main-loop iteration while the page is visible (poll devices, then invalidate()).
    virtual void update(Menu&, uint32_t /*nowMs*/) {}
    // Keys before the default handling (and not while a dialog is open). True: consumed.
    virtual bool handleKey(const Key&, Menu&) { return false; }

    // Rebuild before the next draw.
    void invalidate() { dirty = true; }

    // ---- row helpers (use in build())
    Row& heading(std::string text);
    Row& info(std::string label, Row::TextFn value);
    Row& toggle(std::string label, std::function<bool()> get, std::function<void(bool)> set);
    // One of options() (index); Left/Right step through, Enter opens the list.
    Row& choice(std::string label, std::function<std::vector<std::string>()> options, std::function<int()> get,
                std::function<void(int)> set);
    // A subset of options(): Enter opens a check list (Space/Enter toggle, Esc cancels... see pickMany).
    Row& multiChoice(std::string label, std::function<std::vector<std::string>()> options,
                     std::function<std::vector<bool>()> get, std::function<void(const std::vector<bool>&)> set);
    // An integer in [min, max]; Left/Right +-step (Shift: x10), Enter types it. format: value -> text
    // (default: the number and unit).
    Row& number(std::string label, int min, int max, int step, std::function<int()> get, std::function<void(int)> set,
                std::string unit = {}, std::function<std::string(int)> format = {});
    // A line of text; Enter edits it. set() returns false (and sets *error) to reject the value.
    Row& text(std::string label, std::function<std::string()> get,
              std::function<bool(const std::string&, std::string& error)> set);
    // Enter runs fn.
    Row& action(std::string label, std::function<void(Menu&)> fn);
    // Any other row type.
    Row& add(std::unique_ptr<Row> row);
    void clear();

    std::vector<std::unique_ptr<Row>>& rows() { return rowList; }
    int cursor = -1; // selected row (index into rows()), -1: none yet
    int scroll = 0;  // first visible row
    // Moves the cursor to row i (or the next selectable one).
    void select(int i);

  private:
    friend class Menu;
    std::string pageTitle;
    std::vector<std::unique_ptr<Row>> rowList;
    bool dirty = true;
};

// A modal box over the page (confirm, editors, lists). Internal: use Menu's dialog functions.
class Dialog
{
  public:
    virtual ~Dialog() = default;
    virtual void key(const Key&, Menu&) = 0;
    virtual void textInput(const char* /*utf8*/, Menu&) {}
    virtual bool wantsText() const { return false; }
    virtual void draw(class Painter&, const SDL_FRect& panel) = 0;
};

class Menu
{
  public:
    Menu();
    ~Menu();

    void addPage(std::unique_ptr<Page> page);
    Page* page(const std::string& title);
    Page* currentPage();
    void showPage(int index);

    // The window gets SDL text input while a text editor is open.
    void setWindow(SDL_Window* w) { window = w; }
    // Which keys (besides Esc) close the menu: the [keys] "menu" chord.
    void setCloseKey(std::function<bool(const SDL_KeyboardEvent&)> fn) { isCloseKey = std::move(fn); }

    bool isOpen() const { return open; }
    void openMenu();
    void closeMenu();

    // ---- dialogs (stack: the newest takes the keys)
    void confirm(std::string title, std::string text, std::function<void()> onYes, std::string yes = "Yes",
                 std::string no = "Cancel");
    void message(std::string title, std::string text);
    // Enter: onOk(text, error) - false keeps the editor open and shows the error. Esc cancels.
    // allowed: accepted characters (empty: any printable).
    void editText(std::string title, std::string initial,
                  std::function<bool(const std::string&, std::string& error)> onOk, std::string allowed = {});
    void pickOne(std::string title, std::vector<std::string> options, int current, std::function<void(int)> onPick);
    void pickMany(std::string title, std::vector<std::string> options, std::vector<bool> current,
                  std::function<void(const std::vector<bool>&)> onDone);
    void closeDialog();              // the top one
    void closeDialog(Dialog* which); // a given one (it may no longer be on top)
    bool dialogOpen() const { return !dialogs.empty(); }

    // A line under the list until the next key on the page (errors in red).
    void setStatus(std::string text, bool error = false);

    // ---- wiring (SdlInput)
    // SDL events while open: keys, text input. True if consumed (every key while open).
    bool handleEvent(const SDL_Event& e);
    void update(uint32_t nowMs);
    void draw(SDL_Renderer* r, const FrameLayout& layout);
    // Grows on every visible change (the overlay asks for a redraw).
    uint32_t version() const { return changes; }
    void touch() { ++changes; }

  private:
    void key(const Key& k);
    void moveCursor(Page& p, int delta);
    void updateTextInput();
    void rebuild(Page& p);

    std::vector<std::unique_ptr<Page>> pages;
    std::vector<std::unique_ptr<Dialog>> dialogs;
    int current = 0;
    bool open = false;
    SDL_Window* window = nullptr;
    bool textInputOn = false;
    std::function<bool(const SDL_KeyboardEvent&)> isCloseKey;
    std::string status;
    bool statusError = false;
    uint32_t changes = 0;
    int visibleRows = 10; // from the last draw (PgUp/PgDn)
};

// Drawing helpers with the palette of the F1 help and the pad grid (SdlInput).
class Painter
{
  public:
    struct Rgb
    {
        uint8_t r, g, b;
    };
    // The overlay palette (shared with SdlInput's help panel and PADS badge).
    static constexpr Rgb kPanel{ 0, 0, 0 };        // drawn with kPanelAlpha
    static constexpr uint8_t kPanelAlpha = 225;
    static constexpr Rgb kAccent{ 255, 150, 30 };  // panel border, active tab, selection
    static constexpr Rgb kTitle{ 255, 170, 60 };
    static constexpr Rgb kInk{ 235, 235, 235 };    // keys, values
    static constexpr Rgb kDim{ 150, 150, 150 };    // descriptions
    static constexpr Rgb kFaint{ 85, 85, 85 };     // disabled, inactive tabs
    static constexpr Rgb kOnAccent{ 20, 12, 0 };   // text on kAccent
    static constexpr Rgb kError{ 255, 90, 80 };

    Painter(SDL_Renderer* r, int scale);
    SDL_Renderer* renderer() const { return ren; }
    int scale() const { return s; }
    float charW() const;
    float lineH() const;
    void text(float x, float y, const std::string& str, Rgb c, uint8_t alpha = 255) const;
    void fill(const SDL_FRect& rc, Rgb c, uint8_t alpha = 255) const;
    void outline(const SDL_FRect& rc, Rgb c) const;
    // Characters that fit in w pixels.
    size_t fit(float w) const;

  private:
    SDL_Renderer* ren;
    int s;
};

// "abc...xyz" helpers for a fixed number of characters.
std::string clipRight(const std::string& s, size_t n); // keeps the start
std::string clipLeft(const std::string& s, size_t n);  // keeps the end (paths)

} // namespace menu
} // namespace polypi
