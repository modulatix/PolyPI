#include "frontend/KeyScript.h"

#include "input/Keymap.h"
#include "platform/Log.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace polypi
{
namespace
{
const char* kTag = "script";
constexpr uint16_t kCapsLock = 57;

std::string upper(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::vector<std::string> words(const std::string& line)
{
    std::istringstream in(line);
    std::vector<std::string> w;
    std::string s;
    while (in >> s)
        w.push_back(s);
    return w;
}

bool toInt(const std::string& s, int& out)
{
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str() || *end != 0 || v < 0 || v > 10000000)
        return false;
    out = static_cast<int>(v);
    return true;
}
} // namespace

bool KeyScript::parseKeys(const std::string& token, std::vector<uint16_t>& keys)
{
    keys.clear();
    std::string rest = upper(token);
    for (;;)
    {
        const size_t plus = rest.find('+');
        if (plus == std::string::npos || plus == 0)
            break;
        const std::string mod = rest.substr(0, plus);
        uint16_t code = 0;
        if (mod == "CTRL")
            code = Keymap::scancodeFromName("LCTRL");
        else if (mod == "ALT")
            code = Keymap::scancodeFromName("LALT");
        else if (mod == "SHIFT")
            code = Keymap::scancodeFromName("LSHIFT");
        else if (mod == "GUI" || mod == "CMD")
            code = Keymap::scancodeFromName("LGUI");
        else
            code = Keymap::scancodeFromName(mod);
        if (code == 0)
            return false;
        keys.push_back(code);
        rest = rest.substr(plus + 1);
    }
    const uint16_t key = Keymap::scancodeFromName(rest);
    if (key == 0)
        return false;
    keys.push_back(key);
    return true;
}

bool KeyScript::parseLine(const std::string& rawLine, int lineNo, std::vector<Item>& outItems)
{
    std::string line = rawLine;
    if (const size_t hash = line.find('#'); hash != std::string::npos)
        line = line.substr(0, hash);
    std::vector<std::string> w = words(line);
    if (w.empty())
        return true;
    const std::string cmd = upper(w[0]);
    auto bad = [&](const char* why) {
        PLOG_E(kTag, "line %d: %s: %s", lineNo, why, rawLine.c_str());
        return false;
    };
    auto withOut = [&](std::string s) {
        for (size_t p; (p = s.find("${OUT}")) != std::string::npos;)
            s.replace(p, 6, out);
        return s;
    };
    auto keyItems = [&](const std::vector<uint16_t>& keys, bool down) {
        if (down)
            for (uint16_t k : keys)
                outItems.push_back({ Op::kKeyDown, k, 0, {}, lineNo });
        else
            for (auto it = keys.rbegin(); it != keys.rend(); ++it)
                outItems.push_back({ Op::kKeyUp, *it, 0, {}, lineNo });
    };

    if (cmd == "TAP" || cmd == "DOWN" || cmd == "UP")
    {
        if (w.size() < 2)
            return bad("key expected");
        for (size_t i = 1; i < w.size(); ++i)
        {
            std::vector<uint16_t> keys;
            if (!parseKeys(w[i], keys))
                return bad("unknown key");
            if (cmd == "DOWN")
                keyItems(keys, true);
            else if (cmd == "UP")
                keyItems(keys, false);
            else
            {
                keyItems(keys, true);
                outItems.push_back({ Op::kWait, 0, tapHoldMs, {}, lineNo });
                keyItems(keys, false);
                outItems.push_back({ Op::kWait, 0, tapGapMs, {}, lineNo });
            }
        }
        return true;
    }
    if (cmd == "FLAGTAP")
    {
        if (w.size() < 2)
            return bad("flagtap MOD+KEY");
        for (size_t i = 1; i < w.size(); ++i)
        {
            std::string rest = upper(w[i]);
            SDL_Keymod mod = 0;
            for (size_t plus; (plus = rest.find('+')) != std::string::npos && plus > 0;)
            {
                const std::string m = rest.substr(0, plus);
                if (m == "CTRL" || m == "LCTRL")
                    mod |= SDL_KMOD_LCTRL;
                else if (m == "RCTRL")
                    mod |= SDL_KMOD_RCTRL;
                else if (m == "ALT" || m == "LALT")
                    mod |= SDL_KMOD_LALT;
                else if (m == "RALT")
                    mod |= SDL_KMOD_RALT;
                else if (m == "GUI" || m == "CMD" || m == "LGUI")
                    mod |= SDL_KMOD_LGUI;
                else if (m == "RGUI")
                    mod |= SDL_KMOD_RGUI;
                else
                    return bad("flagtap: unknown modifier");
                rest = rest.substr(plus + 1);
            }
            const uint16_t key = Keymap::scancodeFromName(rest);
            if (key == 0 || mod == 0)
                return bad("flagtap MOD+KEY");
            outItems.push_back({ Op::kKeyDown, key, static_cast<int>(mod), {}, lineNo });
            outItems.push_back({ Op::kWait, 0, tapHoldMs, {}, lineNo });
            outItems.push_back({ Op::kKeyUp, key, static_cast<int>(mod), {}, lineNo });
            outItems.push_back({ Op::kWait, 0, tapGapMs, {}, lineNo });
        }
        return true;
    }
    if (cmd == "HOLD")
    {
        std::vector<uint16_t> keys;
        int ms = 0;
        if (w.size() != 3 || !parseKeys(w[1], keys) || !toInt(w[2], ms))
            return bad("hold KEY MS");
        keyItems(keys, true);
        outItems.push_back({ Op::kWait, 0, ms, {}, lineNo });
        keyItems(keys, false);
        outItems.push_back({ Op::kWait, 0, tapGapMs, {}, lineNo });
        return true;
    }
    if (cmd == "REPEAT")
    {
        int n = 0;
        if (w.size() < 3 || !toInt(w[1], n))
            return bad("repeat N COMMAND");
        std::string rest;
        for (size_t i = 2; i < w.size(); ++i)
            rest += w[i] + " ";
        for (int i = 0; i < n; ++i)
            if (!parseLine(rest, lineNo, outItems))
                return false;
        return true;
    }
    if (cmd == "CAPS")
    {
        if (w.size() != 2 || (upper(w[1]) != "ON" && upper(w[1]) != "OFF"))
            return bad("caps on|off");
        outItems.push_back({ Op::kCaps, 0, upper(w[1]) == "ON" ? 1 : 0, {}, lineNo });
        outItems.push_back({ Op::kWait, 0, tapGapMs, {}, lineNo });
        return true;
    }
    if (cmd == "TYPE")
    {
        std::string text = line.substr(line.find(w[0]) + w[0].size());
        const size_t a = text.find_first_not_of(" \t");
        const size_t b = text.find_last_not_of(" \t");
        if (a == std::string::npos)
            return bad("type TEXT");
        outItems.push_back({ Op::kText, 0, 0, withOut(text.substr(a, b - a + 1)), lineNo });
        outItems.push_back({ Op::kWait, 0, tapGapMs, {}, lineNo });
        return true;
    }
    if (cmd == "WAIT")
    {
        int ms = 0;
        if (w.size() != 2 || !toInt(w[1], ms))
            return bad("wait MS");
        outItems.push_back({ Op::kWait, 0, ms, {}, lineNo });
        return true;
    }
    if (cmd == "TAPTIME")
    {
        if (w.size() != 3 || !toInt(w[1], tapHoldMs) || !toInt(w[2], tapGapMs))
            return bad("taptime HOLD GAP");
        return true;
    }
    if (cmd == "SHOT" || cmd == "FRAME")
    {
        if (w.size() != 2)
            return bad("file name expected");
        outItems.push_back({ cmd == "SHOT" ? Op::kShot : Op::kFrame, 0, 0, withOut(w[1]), lineNo });
        return true;
    }
    if (cmd == "LOG")
    {
        const size_t at = rawLine.find_first_not_of(" \t", rawLine.find(w[0]) + w[0].size());
        outItems.push_back({ Op::kLog, 0, 0, at == std::string::npos ? "" : rawLine.substr(at), lineNo });
        return true;
    }
    if (cmd == "QUIT")
    {
        outItems.push_back({ Op::kQuit, 0, 0, {}, lineNo });
        return true;
    }
    return bad("unknown command");
}

bool KeyScript::load(const std::string& path, const std::string& outDir)
{
    out = outDir.empty() ? "." : outDir;
    std::ifstream in(path);
    if (!in)
    {
        PLOG_E(kTag, "cannot read %s", path.c_str());
        return false;
    }
    std::string line;
    int lineNo = 0;
    std::vector<Item> parsed;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!parseLine(line, ++lineNo, parsed))
            return false;
    }
    items.assign(parsed.begin(), parsed.end());
    PLOG_I(kTag, "%s: %zu steps", path.c_str(), items.size());
    return true;
}

SDL_Keymod KeyScript::modState() const
{
    SDL_Keymod mod = caps ? SDL_KMOD_CAPS : 0;
    for (uint16_t k : downKeys)
    {
        switch (k)
        {
        case SDL_SCANCODE_LCTRL: mod |= SDL_KMOD_LCTRL; break;
        case SDL_SCANCODE_RCTRL: mod |= SDL_KMOD_RCTRL; break;
        case SDL_SCANCODE_LSHIFT: mod |= SDL_KMOD_LSHIFT; break;
        case SDL_SCANCODE_RSHIFT: mod |= SDL_KMOD_RSHIFT; break;
        case SDL_SCANCODE_LALT: mod |= SDL_KMOD_LALT; break;
        case SDL_SCANCODE_RALT: mod |= SDL_KMOD_RALT; break;
        case SDL_SCANCODE_LGUI: mod |= SDL_KMOD_LGUI; break;
        case SDL_SCANCODE_RGUI: mod |= SDL_KMOD_RGUI; break;
        default: break;
        }
    }
    return mod;
}

void KeyScript::pushKey(uint16_t scancode, bool down, SDL_Window* window, SDL_Keymod extraMod)
{
    if (down)
        downKeys.push_back(scancode);
    else
        downKeys.erase(std::remove(downKeys.begin(), downKeys.end(), scancode), downKeys.end());
    SDL_Event e{};
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.timestamp = SDL_GetTicksNS();
    e.key.windowID = window != nullptr ? SDL_GetWindowID(window) : 0;
    e.key.scancode = static_cast<SDL_Scancode>(scancode);
    e.key.mod = modState() | extraMod;
    e.key.key = SDL_GetKeyFromScancode(e.key.scancode, e.key.mod, false);
    e.key.down = down;
    e.key.repeat = false;
    SDL_PushEvent(&e);
}

bool KeyScript::step(uint32_t nowMs, SDL_Window* window)
{
    if (!started)
    {
        started = true;
        nextTime = nowMs;
    }
    while (!items.empty())
    {
        if (static_cast<int32_t>(nowMs - nextTime) < 0)
            return true;
        const Item it = items.front();
        items.pop_front();
        switch (it.op)
        {
        case Op::kKeyDown:
        case Op::kKeyUp:
            pushKey(it.scancode, it.op == Op::kKeyDown, window, static_cast<SDL_Keymod>(it.value));
            break;
        case Op::kCaps:
            caps = it.value != 0;
            pushKey(kCapsLock, true, window);
            pushKey(kCapsLock, false, window);
            break;
        case Op::kText:
        {
            typed.push_back(it.text);
            SDL_Event e{};
            e.type = SDL_EVENT_TEXT_INPUT;
            e.text.timestamp = SDL_GetTicksNS();
            e.text.windowID = window != nullptr ? SDL_GetWindowID(window) : 0;
            e.text.text = typed.back().c_str();
            SDL_PushEvent(&e);
            break;
        }
        case Op::kWait:
            nextTime = nowMs + static_cast<uint32_t>(it.value);
            break;
        case Op::kShot:
            if (!hooks.screenshot || !hooks.screenshot(it.text))
            {
                PLOG_E(kTag, "line %d: screenshot %s failed", it.line, it.text.c_str());
                ++failed;
            }
            break;
        case Op::kFrame:
            if (!hooks.frame || !hooks.frame(it.text))
            {
                PLOG_E(kTag, "line %d: frame %s failed", it.line, it.text.c_str());
                ++failed;
            }
            break;
        case Op::kLog:
            PLOG_I(kTag, "%s", it.text.c_str());
            break;
        case Op::kQuit:
            items.clear();
            return false;
        }
    }
    return false;
}

} // namespace polypi
