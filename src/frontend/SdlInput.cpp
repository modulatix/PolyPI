// SdlInput: SDL key events -> KeyboardInput (buttons, pads, encoder) and the port menu; asks for a redraw
// when the overlay changes. The drawing itself is in SdlInputOverlay.cpp.
#include "frontend/SdlInput.h"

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

void SdlInput::handleEvent(const SDL_Event& e)
{
    const uint32_t now = platform.timerImpl().millis();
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
                    (e.key.mod & SDL_KMOD_CAPS) != 0, now);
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
