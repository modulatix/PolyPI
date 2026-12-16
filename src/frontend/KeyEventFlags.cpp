#include "frontend/KeyEventFlags.h"

#include "input/KeyboardInput.h"

#ifdef __APPLE__
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace polypi
{
namespace
{
#ifdef __APPLE__
// [[NSApplication sharedApplication] currentEvent] through the Objective-C runtime (no .mm file needed).
// Returns false unless it is a key event (NSEventTypeKeyDown/KeyUp) of the given Mac virtual key code.
bool currentKeyEventFlags(uint16_t keyCode, uint64_t& flags)
{
    using MsgId = id (*)(id, SEL);
    using MsgUInt = unsigned long (*)(id, SEL);
    using MsgUShort = unsigned short (*)(id, SEL);
    Class appClass = objc_getClass("NSApplication");
    if (appClass == nullptr)
        return false;
    id app = reinterpret_cast<MsgId>(objc_msgSend)(reinterpret_cast<id>(appClass), sel_registerName("sharedApplication"));
    if (app == nullptr)
        return false;
    id event = reinterpret_cast<MsgId>(objc_msgSend)(app, sel_registerName("currentEvent"));
    if (event == nullptr)
        return false;
    const unsigned long type = reinterpret_cast<MsgUInt>(objc_msgSend)(event, sel_registerName("type"));
    if (type != 10 && type != 11) // NSEventTypeKeyDown, NSEventTypeKeyUp
        return false;
    if (reinterpret_cast<MsgUShort>(objc_msgSend)(event, sel_registerName("keyCode")) != keyCode)
        return false;
    flags = reinterpret_cast<MsgUInt>(objc_msgSend)(event, sel_registerName("modifierFlags"));
    return true;
}

// NSEventModifierFlags (generic) and the device-dependent left/right bits (IOKit's NX_DEVICE*).
uint8_t systemMods(uint64_t f)
{
    uint8_t m = 0;
    auto pick = [&](uint64_t generic, uint64_t left, uint64_t right, uint8_t l, uint8_t r) {
        if (!(f & generic))
            return;
        if (f & right)
            m |= r;
        if ((f & left) || !(f & right))
            m |= l;
    };
    pick(1ull << 18, 0x0001, 0x2000, KeyboardInput::kSysLCtrl, KeyboardInput::kSysRCtrl); // Control
    pick(1ull << 19, 0x0020, 0x0040, KeyboardInput::kSysLAlt, KeyboardInput::kSysRAlt);   // Option
    pick(1ull << 20, 0x0008, 0x0010, KeyboardInput::kSysLGui, KeyboardInput::kSysRGui);   // Command
    return m;
}
#endif
} // namespace

KeyEventFlags::KeyEventFlags()
{
#ifdef __APPLE__
    watching = SDL_AddEventWatch(watch, this);
#endif
}

KeyEventFlags::~KeyEventFlags()
{
    if (watching)
        SDL_RemoveEventWatch(watch, this);
}

bool KeyEventFlags::watch(void* self, SDL_Event* e)
{
#ifdef __APPLE__
    // Only events the Cocoa back end makes from a real NSEvent: they name a keyboard (SDL_PushEvent'd
    // script keys have which = 0) and carry the Mac key code in raw.
    if (e->type != SDL_EVENT_KEY_DOWN || e->key.which == 0)
        return true;
    uint64_t flags = 0;
    if (!currentKeyEventFlags(e->key.raw, flags))
        return true;
    auto* me = static_cast<KeyEventFlags*>(self);
    me->entries[me->next] = { e->key.timestamp, static_cast<uint16_t>(e->key.scancode), systemMods(flags) };
    me->next = (me->next + 1) % kEntries;
#else
    (void)self;
    (void)e;
#endif
    return true;
}

uint8_t KeyEventFlags::modifiers(const SDL_KeyboardEvent& k) const
{
    if (!watching || !k.down)
        return 0;
    for (const Entry& en : entries)
        if (en.timestamp == k.timestamp && en.scancode == static_cast<uint16_t>(k.scancode))
            return en.mods;
    return 0;
}

} // namespace polypi
