#include "input/KeyboardInput.h"

#include <algorithm>

namespace polypi
{
namespace
{
constexpr uint16_t kCapsLock = 57;
constexpr uint16_t kLCtrl = 224, kLAlt = 226, kLGui = 227, kRCtrl = 228, kRAlt = 230, kRGui = 231;
} // namespace

KeyboardInput::KeyboardInput(const Keymap& keymap, SwitchGroupImpl& buttons, SwitchGroupImpl& pads,
                             EncoderImpl& encoder)
  : map(keymap), buttons(buttons), pads(pads), encoder(encoder)
{
    usesCapsLock = map.layerKey(kLayerLock) == kCapsLock;
}

uint8_t KeyboardInput::chordMods() const
{
    // Alt keys that switch layers are not chord modifiers (left Alt+Q is Q in the main layer).
    const uint16_t hold = map.layerKey(kLayerHold);
    const uint16_t escape = map.layerKey(kLayerEscape);
    auto altDown = [&](uint16_t key) { return modDown(key) && key != hold && key != escape; };
    uint8_t mods = kModNone;
    if (modDown(kLCtrl) || modDown(kRCtrl))
        mods |= kModCtrl;
    if (altDown(kLAlt) || altDown(kRAlt))
        mods |= kModAlt;
    if (modDown(kLGui) || modDown(kRGui))
        mods |= kModGui;
    return mods;
}

void KeyboardInput::setCapsLock(bool on)
{
    if (capsLock != on)
    {
        capsLock = on;
        ++stateVersion;
    }
}

void KeyboardInput::setHelpVisible(bool on)
{
    if (help != on)
    {
        help = on;
        ++stateVersion;
    }
}

void KeyboardInput::keyEvent(uint16_t scancode, bool isDownEvent, bool repeat, bool caps, uint32_t nowMs,
                             uint8_t sysMods)
{
    setCapsLock(caps);
    systemMods = sysMods;
    if (repeat || scancode >= kMaxKeys)
        return;

    const uint16_t lockKey = map.layerKey(kLayerLock);
    const uint16_t holdKey = map.layerKey(kLayerHold);
    const uint16_t escapeKey = map.layerKey(kLayerEscape);

    if (!isDownEvent)
    {
        if (!down[scancode])
            return;
        down[scancode] = false;
        if (scancode == holdKey)
            holdKeyDown = false;
        if (scancode == escapeKey)
            escapeKeyDown = false;
        release(scancode, nowMs);
        ++stateVersion;
        return;
    }

    if (down[scancode])
        return; // a second down without an up (focus games): keep the first
    down[scancode] = true;
    ++stateVersion;

    // Port keys (quit, help) first, with every modifier counted: CTRL+ALT+BACKSPACE stays quit even
    // though left Alt is the pads layer's escape key.
    {
        uint8_t raw = chordMods();
        if (modDown(kLAlt) || modDown(kRAlt))
            raw |= kModAlt;
        const KeyAction a = map.mainAction({ scancode, raw });
        if (a.kind == ActionKind::kPort)
        {
            press(a, scancode, nowMs);
            return;
        }
    }

    if (scancode == lockKey && lockKey != 0)
    {
        if (!usesCapsLock)
            lockToggled = !lockToggled;
        return;
    }
    if (scancode == holdKey && holdKey != 0)
    {
        holdKeyDown = true;
        return;
    }
    if (scancode == escapeKey && escapeKey != 0)
    {
        escapeKeyDown = true;
        return;
    }

    const uint8_t mods = chordMods();
    // The escape key (left Alt) may also be held without its own event having come here.
    const bool escaping = escapeKeyDown || (escapeKey != 0 && modDown(escapeKey));
    KeyAction action;
    if (padsLayer() && !escaping && (mods & (kModCtrl | kModGui)) == 0)
    {
        const int pad = map.padForKey(scancode);
        if (pad >= 0)
            action = { ActionKind::kPad, pad };
    }
    if (action.kind == ActionKind::kNone)
    {
        action = map.mainAction({ scancode, mods });
        if (action.kind == ActionKind::kLayer)
            action = {}; // a layer key that is not this layer's key (handled above)
    }
    press(action, scancode, nowMs);
}

void KeyboardInput::press(const KeyAction& action, uint16_t scancode, uint32_t nowMs)
{
    Held& h = held[scancode];
    h = Held{};
    h.action = action;
    h.since = nowMs;
    h.lastRepeat = nowMs;
    const int v = action.value;
    switch (action.kind)
    {
    case ActionKind::kButton:
        if (v >= 0 && v < SwitchGroupImpl::kMaxSwitches && buttonRefs[v]++ == 0)
            buttons.press(v, nowMs);
        break;
    case ActionKind::kPad:
        if (v >= 0 && v < SwitchGroupImpl::kMaxSwitches && padRefs[v]++ == 0)
            pads.press(v, nowMs);
        break;
    case ActionKind::kEncoder:
        switch (v)
        {
        case kEncoderUp: encoder.addClicks(1); break;
        case kEncoderDown: encoder.addClicks(-1); break;
        case kEncoderBigUp: encoder.addDirect(map.encoderBigStep); break;
        case kEncoderBigDown: encoder.addDirect(-map.encoderBigStep); break;
        default: break;
        }
        break;
    case ActionKind::kPort:
        if (v == kPortHelp)
            setHelpVisible(!help);
        else if (v == kPortQuit)
            quit = true;
        else if (v == kPortMenu)
            menuRequest = true;
        break;
    default:
        break;
    }
}

void KeyboardInput::release(uint16_t scancode, uint32_t nowMs)
{
    const KeyAction action = held[scancode].action;
    held[scancode] = Held{};
    const int v = action.value;
    if (action.kind == ActionKind::kButton && v >= 0 && v < SwitchGroupImpl::kMaxSwitches && buttonRefs[v] > 0 &&
        --buttonRefs[v] == 0)
        buttons.release(v, nowMs);
    else if (action.kind == ActionKind::kPad && v >= 0 && v < SwitchGroupImpl::kMaxSwitches && padRefs[v] > 0 &&
             --padRefs[v] == 0)
        pads.release(v, nowMs);
}

void KeyboardInput::releaseAll(uint32_t nowMs)
{
    for (int sc = 0; sc < kMaxKeys; ++sc)
    {
        if (down[sc])
        {
            down[sc] = false;
            release(static_cast<uint16_t>(sc), nowMs);
        }
    }
    holdKeyDown = false;
    escapeKeyDown = false;
    ++stateVersion;
}

void KeyboardInput::update(uint32_t nowMs)
{
    for (int sc = 0; sc < kMaxKeys; ++sc)
    {
        Held& h = held[sc];
        if (h.action.kind != ActionKind::kEncoder || !down[sc])
            continue;
        const uint32_t elapsed = nowMs - h.since;
        const uint32_t delay = static_cast<uint32_t>(map.encoderRepeatDelayMs);
        if (elapsed < delay)
            continue;
        const bool big = h.action.value == kEncoderBigUp || h.action.value == kEncoderBigDown;
        const uint32_t repeatStart = h.since + delay;
        if (static_cast<int32_t>(h.lastRepeat - repeatStart) < 0)
        {
            // The first repeat comes right at the delay, like a key's auto-repeat.
            h.lastRepeat = repeatStart;
            h.accumulated = 1.0;
        }
        double rate = big ? map.encoderBigRepeatRate : map.encoderRepeatRate;
        if (!big && map.encoderRepeatRampMs > 0)
        {
            const double t = std::min(1.0, static_cast<double>(elapsed - delay) / map.encoderRepeatRampMs);
            rate += (map.encoderRepeatMaxRate - map.encoderRepeatRate) * t;
        }
        h.accumulated += rate * static_cast<double>(nowMs - h.lastRepeat) / 1000.0;
        h.lastRepeat = nowMs;
        const int n = static_cast<int>(h.accumulated);
        if (n <= 0)
            continue;
        h.accumulated -= n;
        switch (h.action.value)
        {
        case kEncoderUp: encoder.addClicks(n); break;
        case kEncoderDown: encoder.addClicks(-n); break;
        case kEncoderBigUp: encoder.addDirect(n * map.encoderBigStep); break;
        case kEncoderBigDown: encoder.addDirect(-n * map.encoderBigStep); break;
        default: break;
        }
    }
}

} // namespace polypi
