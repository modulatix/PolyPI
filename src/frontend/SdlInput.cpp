// SdlInput: SDL key events -> KeyboardInput (buttons, pads, encoder) and the port menu; asks for a redraw
// when the overlay changes. The drawing itself is in SdlInputOverlay.cpp.
#include "frontend/SdlInput.h"

#include "platform/Log.h"
#include "platform/PlatformImpl.h"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <vector>

namespace polypi
{
namespace
{
// SDL modifiers -> Keymap chord modifiers (Shift is never a chord modifier).
uint8_t chordMods(SDL_Keymod mod)
{
    uint8_t m = kModNone;
    if (mod & SDL_KMOD_CTRL)
        m |= kModCtrl;
    if (mod & SDL_KMOD_ALT)
        m |= kModAlt;
    if (mod & SDL_KMOD_GUI)
        m |= kModGui;
    return m;
}

// The modifier keys SDL says are held with a key event (KeyboardInput::SystemMod bits): its own
// modifier state, built from the modifier keys' events it saw, and on Wayland/X11 from the compositor's
// or X server's modifier state (which includes keys the keymap turns into Ctrl, e.g. ctrl:nocaps).
uint8_t sdlModifierKeys(SDL_Keymod mod)
{
    uint8_t m = 0;
    if (mod & SDL_KMOD_LCTRL)
        m |= KeyboardInput::kSysLCtrl;
    if (mod & SDL_KMOD_RCTRL)
        m |= KeyboardInput::kSysRCtrl;
    if (mod & SDL_KMOD_LALT)
        m |= KeyboardInput::kSysLAlt;
    if (mod & SDL_KMOD_RALT)
        m |= KeyboardInput::kSysRAlt;
    if (mod & SDL_KMOD_LGUI)
        m |= KeyboardInput::kSysLGui;
    if (mod & SDL_KMOD_RGUI)
        m |= KeyboardInput::kSysRGui;
    return m;
}
} // namespace

SdlInput::SdlInput(PlatformImpl& platform, const Keymap& keymap)
  : platform(platform), map(keymap),
    kb(keymap, platform.buttonsImpl(), platform.padsImpl(), platform.encoderImpl())
{
    kb.setCapsLock((SDL_GetModState() & SDL_KMOD_CAPS) != 0);
}

void SdlInput::attach(SdlVideo& v)
{
    video = &v;
    settings.setWindow(v.window());
    settings.setCloseKey([this](const SDL_KeyboardEvent& k) {
        const KeyAction a = map.mainAction({ static_cast<uint16_t>(k.scancode), chordMods(k.mod) });
        return a.kind == ActionKind::kPort && a.value == kPortMenu;
    });
    v.setEventHandler([this](const SDL_Event& e) { handleEvent(e); });
    v.setOverlay([this](SDL_Renderer* r, const FrameLayout& layout) { draw(r, layout); });
}

uint8_t SdlInput::heldModifiers(const SDL_KeyboardEvent& k) const
{
    return sdlModifierKeys(k.mod) | keyFlags.modifiers(k);
}

void SdlInput::handleEvent(const SDL_Event& e)
{
    const uint32_t now = platform.timerImpl().millis();
    if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && !e.key.repeat)
    {
        // --log-level debug: what the system delivered, for reports like "this key does nothing".
        const char* name = Keymap::nameFromScancode(static_cast<uint16_t>(e.key.scancode));
        PLOG_D("keys", "%s %s (scancode %d), SDL modifiers 0x%04x, held modifier keys 0x%02x",
               e.type == SDL_EVENT_KEY_DOWN ? "down" : "up", name != nullptr ? name : "?",
               static_cast<int>(e.key.scancode), static_cast<unsigned>(e.key.mod),
               static_cast<unsigned>(heldModifiers(e.key)));
    }
    if (settings.isOpen())
    {
        // The menu takes every key; only the quit chord still quits.
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)
        {
            const KeyAction a = map.mainAction({ static_cast<uint16_t>(e.key.scancode), chordMods(e.key.mod) });
            if (a.kind == ActionKind::kPort && a.value == kPortQuit)
            {
                quitFromMenu = true;
                return;
            }
        }
        if (settings.handleEvent(e))
        {
            if (!settings.isOpen()) // closed by this key: the pads layer follows Caps Lock again
                kb.setCapsLock((e.key.mod & SDL_KMOD_CAPS) != 0);
            return;
        }
    }
    switch (e.type)
    {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        kb.keyEvent(static_cast<uint16_t>(e.key.scancode), e.type == SDL_EVENT_KEY_DOWN, e.key.repeat,
                    (e.key.mod & SDL_KMOD_CAPS) != 0, now, heldModifiers(e.key));
        if (kb.takeMenuRequest())
        {
            // Nothing stays pressed in the tracker while the menu has the keyboard.
            kb.releaseAll(now);
            kb.setHelpVisible(false);
            settings.openMenu();
        }
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        if (!ignoreFocus)
            kb.releaseAll(now);
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        if (!ignoreFocus)
            kb.setCapsLock((SDL_GetModState() & SDL_KMOD_CAPS) != 0);
        break;
    default:
        break;
    }
}

void SdlInput::update()
{
    const uint32_t now = platform.timerImpl().millis();
    kb.update(now);
    settings.update(now);
    if (video != nullptr && settings.version() != shownMenu)
    {
        shownMenu = settings.version();
        video->requestRedraw();
    }
    const uint32_t leds = platform.ledsImpl().changeCount();
    const bool pads = kb.padsLayer();
    // Autohide: any key while the pads layer is on (or turning it on) counts as pad activity.
    if (pads && (!wasPadsLayer || kb.version() != shownVersion))
        lastPadActivity = now;
    wasPadsLayer = pads;
    const bool hidden = padOverlay.autohideMs > 0 && now - lastPadActivity > static_cast<uint32_t>(padOverlay.autohideMs);
    // MIDI activity: a message lights its mark for 120 ms.
    const midi::Router::Activity midiNow = platform.midi().activity();
    if (midiNow.in != midiInSeen)
    {
        midiInSeen = midiNow.in;
        midiInUntil = now + 120;
    }
    if (midiNow.out != midiOutSeen)
    {
        midiOutSeen = midiNow.out;
        midiOutUntil = now + 120;
    }
    const int midiState = (static_cast<int32_t>(midiInUntil - now) > 0 ? 1 : 0) |
                          (static_cast<int32_t>(midiOutUntil - now) > 0 ? 2 : 0) | (midiNow.enabled ? 4 : 0) |
                          (midiNow.connected << 3);
    if (video != nullptr && midiState != midiShown)
    {
        midiShown = midiState;
        video->requestRedraw();
    }
    if (video != nullptr && (kb.version() != shownVersion || leds != shownLeds || hidden != gridHidden))
    {
        shownVersion = kb.version();
        shownLeds = leds;
        gridHidden = hidden;
        video->requestRedraw();
    }
}

} // namespace polypi
