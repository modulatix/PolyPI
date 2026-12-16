// Tests of the keyboard control: keymap parsing, layers, hold timing, encoder acceleration.
// The firmware is not running: the devices' callbacks are recorded here.
#include "input/InputDevices.h"
#include "input/KeyboardInput.h"
#include "input/Keymap.h"
#include "config/PortConfig.h"

#include <cstdio>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace
{
int failures = 0;
int checks = 0;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++failures;                                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
        }                                                                                          \
    } while (0)

struct Event
{
    char group; // 'b' button, 'p' pad, 'e' encoder
    int kind;   // SwitchGroup::ActionType, or the encoder value
    int idx;
    bool operator==(const Event& o) const { return group == o.group && kind == o.kind && idx == o.idx; }
};
std::vector<Event> events;
SwitchGroupImpl* gButtons = nullptr;
bool pressedSeenInPush = true;

void bPush(uint8_t n)
{
    events.push_back({ 'b', SwitchGroup::kPress, n });
    pressedSeenInPush = gButtons->isButtonPressed(n);
}
void bRelease(uint8_t n) { events.push_back({ 'b', SwitchGroup::kRelease, n }); }
void bHold(uint8_t n) { events.push_back({ 'b', SwitchGroup::kHold, n }); }
void pPush(uint8_t n) { events.push_back({ 'p', SwitchGroup::kPress, n }); }
void pRelease(uint8_t n) { events.push_back({ 'p', SwitchGroup::kRelease, n }); }
void pHold(uint8_t n) { events.push_back({ 'p', SwitchGroup::kHold, n }); }
void pot(uint8_t, int16_t v) { events.push_back({ 'e', v, 0 }); }

uint16_t sc(const char* name) { return polypi::Keymap::scancodeFromName(name); }

struct Rig
{
    polypi::Keymap map;
    SwitchGroupImpl buttons, pads;
    EncoderImpl encoder;
    polypi::KeyboardInput kb{ map, buttons, pads, encoder };
    bool caps = false;
    uint32_t now = 1000;
    Rig()
    {
        gButtons = &buttons;
        buttons.setActionCallback(SwitchGroup::kPress, bPush);
        buttons.setActionCallback(SwitchGroup::kRelease, bRelease);
        buttons.setActionCallback(SwitchGroup::kHold, bHold);
        pads.setActionCallback(SwitchGroup::kPress, pPush);
        pads.setActionCallback(SwitchGroup::kRelease, pRelease);
        pads.setActionCallback(SwitchGroup::kHold, pHold);
        encoder.setChangeCallback(pot);
        events.clear();
    }
    void down(const char* k, uint8_t systemMods = 0) { kb.keyEvent(sc(k), true, false, caps, now, systemMods); }
    void up(const char* k, uint8_t systemMods = 0) { kb.keyEvent(sc(k), false, false, caps, now, systemMods); }
    // A key with modifiers the system reports, without key events of the modifiers themselves.
    void tapWith(const char* k, uint8_t systemMods) { down(k, systemMods), up(k, systemMods); }
    void tap(const char* k) { down(k), up(k); }
    void tick(uint32_t ms)
    {
        for (uint32_t i = 0; i < ms; ++i)
        {
            ++now;
            kb.update(now);
            buttons.update(now);
            pads.update(now);
            encoder.update(now);
        }
    }
};

void testKeymapParse()
{
    polypi::KeyChord c;
    CHECK(polypi::Keymap::parseChord("ctrl+q", c) && c.scancode == 20 && c.mods == polypi::kModCtrl);
    CHECK(polypi::Keymap::parseChord("KP_PLUS", c) && c.scancode == 87 && c.mods == 0);
    CHECK(polypi::Keymap::parseChord("CTRL+ALT+BACKSPACE", c) && c.mods == (polypi::kModCtrl | polypi::kModAlt));
    CHECK(!polypi::Keymap::parseChord("SHIFT+Q", c));
    CHECK(!polypi::Keymap::parseChord("NOPE", c));
    polypi::Keymap map;
    CHECK(map.padForKey(sc("Q")) == 12);
    CHECK(map.padForKey(sc("1")) == 0);
    CHECK(map.padForKey(sc("SLASH")) == 45);
    CHECK(map.padForKey(sc("BACKSLASH")) == 35);
    CHECK(map.mainAction({ sc("Q"), 0 }).kind == polypi::ActionKind::kEncoder);
    CHECK(map.mainAction({ sc("F2"), 0 }).value == 22);
    CHECK(map.layerKey(polypi::kLayerLock) == sc("CAPSLOCK"));

    // [keys] overrides
    char path[] = "/tmp/polypi_keys_XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);
    {
        std::ofstream f(path);
        f << "[keys]\nplay = TAB, SPACE\nrec = none\npad46 = RSHIFT\nencoder_big_step = 5\nbogus = Q\npad0 = NOKEY\n";
    }
    polypi::PortConfig cfg;
    CHECK(cfg.load(path));
    CHECK(map.load(cfg) == 2);
    CHECK(map.mainAction({ sc("TAB"), 0 }).value == 23);
    CHECK(map.mainAction({ sc("SPACE"), 0 }).value == 23);
    CHECK(map.mainAction({ sc("R"), 0 }).kind == polypi::ActionKind::kNone);
    CHECK(map.padForKey(sc("RSHIFT")) == 46);
    CHECK(map.padForKey(sc("1")) == -1);
    CHECK(map.encoderBigStep == 5);
    unlink(path);
}

void testLayers()
{
    Rig r;
    // main layer: Q is the encoder, arrows are buttons
    r.tap("UP");
    CHECK(events.size() == 2 && events[0] == (Event{ 'b', SwitchGroup::kPress, 26 }) &&
          events[1] == (Event{ 'b', SwitchGroup::kRelease, 26 }));
    CHECK(!pressedSeenInPush); // as on the device: not "pressed" inside its own push callback
    events.clear();
    r.tap("Q");
    r.tick(1);
    CHECK(events.size() == 1 && events[0] == (Event{ 'e', 1, 0 }));
    events.clear();

    // Caps Lock: pads layer
    r.caps = true;
    r.tap("CAPSLOCK");
    CHECK(r.kb.padsLayer());
    r.down("Q");
    CHECK(events.size() == 1 && events[0] == (Event{ 'p', SwitchGroup::kPress, 12 }));
    // layer changes while the key is down: the release still goes to the pad
    r.caps = false;
    r.tap("CAPSLOCK");
    CHECK(!r.kb.padsLayer());
    r.up("Q");
    CHECK(events.size() == 2 && events[1] == (Event{ 'p', SwitchGroup::kRelease, 12 }));
    events.clear();

    // keys without a pad keep working in the pads layer
    r.caps = true;
    r.tap("CAPSLOCK");
    r.tap("SPACE");
    CHECK(events.size() == 2 && events[0] == (Event{ 'b', SwitchGroup::kPress, 23 }));
    events.clear();
    // left Alt: main layer keys (encoder on Alt+Q, Alt+Ctrl+Q big step)
    r.tick(200);
    events.clear();
    r.down("LALT");
    r.tap("Q");
    r.tick(1);
    CHECK(events.size() == 1 && events[0] == (Event{ 'e', 1, 0 }));
    events.clear();
    r.tick(200);
    events.clear();
    r.down("LCTRL");
    r.tap("A");
    r.tick(1);
    CHECK(events.size() == 1 && events[0] == (Event{ 'e', -10, 0 }));
    r.up("LCTRL");
    r.up("LALT");
    events.clear();
    r.caps = false;
    r.tap("CAPSLOCK");

    // right Alt held: pads layer momentarily
    r.down("RALT");
    CHECK(r.kb.padsLayer());
    r.tap("1");
    CHECK(events.size() == 2 && events[0] == (Event{ 'p', SwitchGroup::kPress, 0 }));
    r.up("RALT");
    CHECK(!r.kb.padsLayer());
    events.clear();
    r.tap("1");
    CHECK(events.size() == 2 && events[0] == (Event{ 'b', SwitchGroup::kPress, 0 }));
    events.clear();

    // two keys on one button: released with the last
    r.down("ENTER");
    r.down("INSERT");
    r.up("ENTER");
    CHECK(events.size() == 1);
    r.up("INSERT");
    CHECK(events.size() == 2 && events[1] == (Event{ 'b', SwitchGroup::kRelease, 25 }));
    events.clear();

    // quit and help
    r.down("LCTRL");
    r.down("LALT");
    r.tap("BACKSPACE");
    CHECK(r.kb.quitRequested());
    CHECK(events.empty()); // not Delete
    r.kb.releaseAll(r.now);
    r.tap("F1");
    CHECK(r.kb.helpVisible());
    // F12: the port settings menu, reported once
    r.tap("F12");
    CHECK(r.kb.takeMenuRequest());
    CHECK(!r.kb.takeMenuRequest());
    CHECK(events.empty());
}

// Ctrl+Q / Ctrl+A (encoder +-10): Ctrl from its own key event (left or right) or only from the modifier
// state the system reports with the key (the Ctrl event was lost on the way) - Ctrl+A must never turn
// into a bare A (-1).
void testBigStep()
{
    using KI = polypi::KeyboardInput;
    Rig r;
    auto encoderSum = [&]() {
        r.tick(1);
        int sum = 0;
        for (const Event& ev : events)
            sum += ev.group == 'e' ? ev.kind : 0;
        events.clear();
        r.tick(200); // next taps in a new encoder window
        events.clear();
        return sum;
    };
    r.down("LCTRL");
    r.tap("A");
    CHECK(encoderSum() == -10);
    r.tap("Q");
    CHECK(encoderSum() == 10);
    r.up("LCTRL");
    r.down("RCTRL");
    r.tap("A");
    CHECK(encoderSum() == -10);
    r.up("RCTRL");

    r.tapWith("A", KI::kSysLCtrl);
    CHECK(encoderSum() == -10);
    r.tapWith("Q", KI::kSysRCtrl);
    CHECK(encoderSum() == 10);
    r.tap("A"); // the system's modifiers do not stick to the next key
    CHECK(encoderSum() == -1);

    // the port menu took Ctrl's key event (released everything), Ctrl still held when it closes
    r.down("LCTRL");
    r.kb.releaseAll(r.now);
    r.tapWith("A", KI::kSysLCtrl);
    CHECK(encoderSum() == -10);
    r.up("LCTRL");

    // pads layer: Ctrl+A is the encoder, not pad 24; left Alt known only from the system still escapes
    r.caps = true;
    r.tap("CAPSLOCK");
    r.tapWith("A", KI::kSysLCtrl);
    CHECK(encoderSum() == -10);
    r.tapWith("A", KI::kSysLAlt);
    CHECK(encoderSum() == -1);
    r.tapWith("A", KI::kSysLAlt | KI::kSysLCtrl);
    CHECK(encoderSum() == -10);
    r.tap("A");
    CHECK(events.size() == 2 && events[0] == (Event{ 'p', SwitchGroup::kPress, 24 }));
    events.clear();
    r.caps = false;
    r.tap("CAPSLOCK");

    // holding Ctrl+A repeats the big step
    r.down("LCTRL");
    r.down("A");
    r.tick(1);
    events.clear();
    r.tick(1000); // first repeat at 400 ms, then 8 per second
    int sum = 0;
    for (const Event& ev : events)
        sum += ev.kind;
    CHECK(sum <= -50 && sum % 10 == 0);
    r.up("A");
    r.up("LCTRL");
    events.clear();

    // quit with modifiers known only from the system
    r.tapWith("BACKSPACE", KI::kSysLCtrl | KI::kSysLAlt);
    CHECK(r.kb.quitRequested());
    CHECK(events.empty());
}

void testHold()
{
    Rig r;
    r.down("DOWN");
    r.tick(333);
    CHECK(events.size() == 1); // the first hold comes after more than holdTime
    r.tick(1);
    CHECK(events.size() == 2 && events[1] == (Event{ 'b', SwitchGroup::kHold, 31 }));
    r.tick(234); // 333 - 100 = 233 ms to the next one
    CHECK(events.size() == 3);
    r.tick(144); // then 333 - 190
    CHECK(events.size() == 4);
    r.up("DOWN");
    CHECK(events.back() == (Event{ 'b', SwitchGroup::kRelease, 31 }));
    events.clear();
    r.kb.releaseAll(r.now);
    r.down("LEFT");
    r.kb.releaseAll(r.now);
    CHECK(events.size() == 2 && events[1] == (Event{ 'b', SwitchGroup::kRelease, 30 }));
}

void testEncoder()
{
    EncoderImpl e;
    CHECK(e.acceleration() == 3);
    CHECK(e.accelerate(1) == 1);
    CHECK(e.accelerate(2) == 2);
    CHECK(e.accelerate(3) == 14); // 12 pulses -> 57 in table 3
    CHECK(e.accelerate(-3) == -14);
    e.setAcceleration(0);
    CHECK(e.accelerate(3) == 3);

    Rig r;
    // taps within one 100 ms window are summed
    r.tap("Q");
    r.tick(1);
    r.tap("Q");
    r.tick(10);
    CHECK(events.size() == 1);
    r.tick(100);
    CHECK(events.size() == 2 && events[1] == (Event{ 'e', 1, 0 }));
    events.clear();
    // auto-repeat: nothing before the delay, then clicks, faster over time
    r.tick(500);
    r.down("A");
    r.tick(1);
    CHECK(events.size() == 1);
    r.tick(390);
    CHECK(events.size() == 1);
    r.tick(1000);
    int sum1 = 0;
    for (const Event& ev : events)
        sum1 += ev.kind;
    CHECK(sum1 <= -10);
    events.clear();
    r.tick(3000);
    int sum2 = 0;
    for (const Event& ev : events)
        sum2 += ev.kind;
    CHECK(sum2 < sum1 * 3); // accelerated: more per second than at the start
    r.up("A");
    r.tick(200);
    events.clear();
    r.tick(500);
    CHECK(events.empty());
}
} // namespace

int main()
{
    testKeymapParse();
    testLayers();
    testBigStep();
    testHold();
    testEncoder();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
