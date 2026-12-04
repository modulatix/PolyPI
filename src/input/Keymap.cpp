#include "input/Keymap.h"

#include "platform/Log.h"
#include "config/PortConfig.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace polypi
{
namespace
{
const char* kTag = "keys";

// interfaceButton indices (core/interface/core/interfaceDefs.h); kept here as numbers so this file
// does not pull in the firmware's interface headers.
enum Button : int
{
    kBtnScreen1 = 0, // interfaceButton0..7: the buttons under the screen, left to right
    kBtnParams = 8,
    kBtnPerformance = 9,
    kBtnFile = 10,
    kBtnConfig = 11,
    kBtnMaster = 12,
    kBtnSampleLoad = 13,
    kBtnSamplePlay = 14,
    kBtnSampleEdit = 15,
    kBtnSampleRec = 16,
    kBtnSong = 17,
    kBtnNote = 18,
    kBtnInstr = 19,
    kBtnFx2 = 20, // interfaceButtonVol
    kBtnFx1 = 21, // interfaceButtonFx
    kBtnPattern = 22,
    kBtnPlay = 23,
    kBtnCopy = 24,
    kBtnInsert = 25,
    kBtnUp = 26,
    kBtnDelete = 27,
    kBtnRec = 28,
    kBtnShift = 29,
    kBtnLeft = 30,
    kBtnDown = 31,
    kBtnRight = 32,
};

struct KeyName
{
    const char* name;
    uint16_t code;
    const char* label; // on the pad grid
};

// USB HID usages (= SDL_Scancode values).
const KeyName kKeyNames[] = {
    { "A", 4, "A" },        { "B", 5, "B" },        { "C", 6, "C" },        { "D", 7, "D" },
    { "E", 8, "E" },        { "F", 9, "F" },        { "G", 10, "G" },       { "H", 11, "H" },
    { "I", 12, "I" },       { "J", 13, "J" },       { "K", 14, "K" },       { "L", 15, "L" },
    { "M", 16, "M" },       { "N", 17, "N" },       { "O", 18, "O" },       { "P", 19, "P" },
    { "Q", 20, "Q" },       { "R", 21, "R" },       { "S", 22, "S" },       { "T", 23, "T" },
    { "U", 24, "U" },       { "V", 25, "V" },       { "W", 26, "W" },       { "X", 27, "X" },
    { "Y", 28, "Y" },       { "Z", 29, "Z" },       { "1", 30, "1" },       { "2", 31, "2" },
    { "3", 32, "3" },       { "4", 33, "4" },       { "5", 34, "5" },       { "6", 35, "6" },
    { "7", 36, "7" },       { "8", 37, "8" },       { "9", 38, "9" },       { "0", 39, "0" },
    { "ENTER", 40, "Ent" }, { "ESC", 41, "Esc" },   { "BACKSPACE", 42, "Bks" }, { "TAB", 43, "Tab" },
    { "SPACE", 44, "Spc" }, { "MINUS", 45, "-" },   { "EQUALS", 46, "=" },  { "LBRACKET", 47, "[" },
    { "RBRACKET", 48, "]" }, { "BACKSLASH", 49, "\\" }, { "NONUSHASH", 50, "#" }, { "SEMICOLON", 51, ";" },
    { "APOSTROPHE", 52, "'" }, { "GRAVE", 53, "`" }, { "COMMA", 54, "," },  { "PERIOD", 55, "." },
    { "SLASH", 56, "/" },   { "CAPSLOCK", 57, "Cap" }, { "F1", 58, "F1" },  { "F2", 59, "F2" },
    { "F3", 60, "F3" },     { "F4", 61, "F4" },     { "F5", 62, "F5" },     { "F6", 63, "F6" },
    { "F7", 64, "F7" },     { "F8", 65, "F8" },     { "F9", 66, "F9" },     { "F10", 67, "F10" },
    { "F11", 68, "F11" },   { "F12", 69, "F12" },   { "PRINTSCREEN", 70, "Prt" }, { "SCROLLLOCK", 71, "Scr" },
    { "PAUSE", 72, "Pse" }, { "INSERT", 73, "Ins" }, { "HOME", 74, "Hom" },  { "PAGEUP", 75, "PgU" },
    { "DELETE", 76, "Del" }, { "END", 77, "End" },  { "PAGEDOWN", 78, "PgD" }, { "RIGHT", 79, ">" },
    { "LEFT", 80, "<" },    { "DOWN", 81, "v" },    { "UP", 82, "^" },      { "NUMLOCK", 83, "Num" },
    { "KP_DIVIDE", 84, "/" }, { "KP_MULTIPLY", 85, "*" }, { "KP_MINUS", 86, "-" }, { "KP_PLUS", 87, "+" },
    { "KP_ENTER", 88, "Ent" }, { "KP_1", 89, "1" },  { "KP_2", 90, "2" },    { "KP_3", 91, "3" },
    { "KP_4", 92, "4" },    { "KP_5", 93, "5" },    { "KP_6", 94, "6" },    { "KP_7", 95, "7" },
    { "KP_8", 96, "8" },    { "KP_9", 97, "9" },    { "KP_0", 98, "0" },    { "KP_PERIOD", 99, "." },
    { "NONUSBACKSLASH", 100, "<>" }, { "LCTRL", 224, "Ctl" }, { "LSHIFT", 225, "Sft" }, { "LALT", 226, "Alt" },
    { "LGUI", 227, "Gui" }, { "RCTRL", 228, "Ctl" }, { "RSHIFT", 229, "Sft" }, { "RALT", 230, "Alt" },
    { "RGUI", 231, "Gui" },
};

// Aliases accepted when reading [keys].
const KeyName kAliases[] = {
    { "RETURN", 40, nullptr },   { "ESCAPE", 41, nullptr }, { "DEL", 76, nullptr },   { "INS", 73, nullptr },
    { "PGUP", 75, nullptr },     { "PGDN", 78, nullptr },   { "CAPS", 57, nullptr },  { "LEFTBRACKET", 47, nullptr },
    { "RIGHTBRACKET", 48, nullptr }, { "BACKQUOTE", 53, nullptr }, { "QUOTE", 52, nullptr }, { "DOT", 55, nullptr },
    { "LOPTION", 226, nullptr }, { "ROPTION", 230, nullptr }, { "LCMD", 227, nullptr }, { "RCMD", 231, nullptr },
};

std::string upper(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

KeyAction button(int idx) { return { ActionKind::kButton, idx }; }

std::vector<ActionInfo> buildActions()
{
    std::vector<ActionInfo> a = {
        { "up", button(kBtnUp), "Up" },
        { "down", button(kBtnDown), "Down" },
        { "left", button(kBtnLeft), "Left" },
        { "right", button(kBtnRight), "Right" },
        { "shift", button(kBtnShift), "Shift" },
        { "play", button(kBtnPlay), "Play" },
        { "rec", button(kBtnRec), "Rec" },
        { "copy", button(kBtnCopy), "Copy (Shift: paste)" },
        { "insert", button(kBtnInsert), "Insert" },
        { "delete", button(kBtnDelete), "Delete" },
        { "encoder_up", { ActionKind::kEncoder, kEncoderUp }, "Encoder +1" },
        { "encoder_down", { ActionKind::kEncoder, kEncoderDown }, "Encoder -1" },
        { "encoder_big_up", { ActionKind::kEncoder, kEncoderBigUp }, "Encoder +big" },
        { "encoder_big_down", { ActionKind::kEncoder, kEncoderBigDown }, "Encoder -big" },
        { "screen1", button(kBtnScreen1 + 0), "Screen button 1" },
        { "screen2", button(kBtnScreen1 + 1), "Screen button 2" },
        { "screen3", button(kBtnScreen1 + 2), "Screen button 3" },
        { "screen4", button(kBtnScreen1 + 3), "Screen button 4" },
        { "screen5", button(kBtnScreen1 + 4), "Screen button 5" },
        { "screen6", button(kBtnScreen1 + 5), "Screen button 6" },
        { "screen7", button(kBtnScreen1 + 6), "Screen button 7" },
        { "screen8", button(kBtnScreen1 + 7), "Screen button 8" },
        { "pattern", button(kBtnPattern), "Pattern" },
        { "song", button(kBtnSong), "Song" },
        { "params", button(kBtnParams), "Instr params" },
        { "performance", button(kBtnPerformance), "Performance" },
        { "sample_load", button(kBtnSampleLoad), "Sample load" },
        { "sample_play", button(kBtnSamplePlay), "Sample play" },
        { "sample_edit", button(kBtnSampleEdit), "Sample edit" },
        { "sample_rec", button(kBtnSampleRec), "Sample rec" },
        { "file", button(kBtnFile), "File" },
        { "config", button(kBtnConfig), "Config" },
        { "master", button(kBtnMaster), "Master" },
        { "note", button(kBtnNote), "Note" },
        { "instr", button(kBtnInstr), "Instr" },
        { "fx1", button(kBtnFx1), "Fx1" },
        { "fx2", button(kBtnFx2), "Fx2" },
        { "help", { ActionKind::kPort, kPortHelp }, "Key help" },
        { "quit", { ActionKind::kPort, kPortQuit }, "Quit PolyPI" },
        { "menu", { ActionKind::kPort, kPortMenu }, "Port settings" },
        { "pads_lock", { ActionKind::kLayer, kLayerLock }, "Pads layer on/off" },
        { "pads_hold", { ActionKind::kLayer, kLayerHold }, "Pads layer while held" },
        { "pads_escape", { ActionKind::kLayer, kLayerEscape }, "Main keys in pads layer" },
    };
    static const char* const kPadNames[Keymap::kPadCount] = {
        "pad0",  "pad1",  "pad2",  "pad3",  "pad4",  "pad5",  "pad6",  "pad7",  "pad8",  "pad9",  "pad10", "pad11",
        "pad12", "pad13", "pad14", "pad15", "pad16", "pad17", "pad18", "pad19", "pad20", "pad21", "pad22", "pad23",
        "pad24", "pad25", "pad26", "pad27", "pad28", "pad29", "pad30", "pad31", "pad32", "pad33", "pad34", "pad35",
        "pad36", "pad37", "pad38", "pad39", "pad40", "pad41", "pad42", "pad43", "pad44", "pad45", "pad46", "pad47",
    };
    for (int i = 0; i < Keymap::kPadCount; ++i)
        a.push_back({ kPadNames[i], { ActionKind::kPad, i }, "Pad" });
    return a;
}

struct DefaultBinding
{
    const char* action;
    const char* keys;
};

// The built-in layout (docs/keyboard.md).
const DefaultBinding kDefaults[] = {
    { "up", "UP" },
    { "down", "DOWN" },
    { "left", "LEFT" },
    { "right", "RIGHT" },
    { "shift", "LSHIFT RSHIFT" },
    { "play", "SPACE" },
    { "rec", "R" },
    { "copy", "C" },
    { "insert", "ENTER INSERT" },
    { "delete", "BACKSPACE DELETE" },
    { "encoder_up", "Q KP_PLUS" },
    { "encoder_down", "A KP_MINUS" },
    { "encoder_big_up", "CTRL+Q CTRL+KP_PLUS" },
    { "encoder_big_down", "CTRL+A CTRL+KP_MINUS" },
    { "screen1", "1" },
    { "screen2", "2" },
    { "screen3", "3" },
    { "screen4", "4" },
    { "screen5", "5" },
    { "screen6", "6" },
    { "screen7", "7" },
    { "screen8", "8" },
    { "pattern", "F2 P" },
    { "song", "F3 S" },
    { "params", "F4" },
    { "performance", "F5" },
    { "sample_load", "F6" },
    { "sample_play", "F7" },
    { "sample_edit", "F8" },
    { "sample_rec", "F9" },
    { "file", "F10" },
    { "config", "F11" },
    { "master", "M" },
    { "note", "HOME N" },
    { "instr", "END I" },
    { "fx1", "PAGEUP F" },
    { "fx2", "PAGEDOWN V" },
    { "help", "F1" },
    { "quit", "CTRL+ALT+BACKSPACE GUI+Q" },
    { "menu", "F12" },
    { "pads_lock", "CAPSLOCK" },
    { "pads_hold", "RALT" },
    { "pads_escape", "LALT" },
};

// Pads: 4 QWERTY rows = 4 pad rows of 12. The bottom row has 10 keys; pads 46/47 have no default.
const char* const kPadDefaults[Keymap::kPadCount] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "MINUS", "EQUALS",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "LBRACKET", "RBRACKET",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "SEMICOLON", "APOSTROPHE", "BACKSLASH NONUSHASH",
    "Z", "X", "C", "V", "B", "N", "M", "COMMA", "PERIOD", "SLASH", "none", "none",
};

std::vector<std::string> splitTokens(const std::string& value)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : value)
    {
        if (c == ' ' || c == '\t' || c == ',')
        {
            if (!cur.empty())
                out.push_back(cur);
            cur.clear();
        }
        else
            cur += c;
    }
    if (!cur.empty())
        out.push_back(cur);
    return out;
}
} // namespace

const std::vector<ActionInfo>& Keymap::actions()
{
    static const std::vector<ActionInfo> list = buildActions();
    return list;
}

const ActionInfo* Keymap::findAction(const std::string& name)
{
    for (const ActionInfo& a : actions())
        if (iequals(a.name, name))
            return &a;
    return nullptr;
}

Keymap::Keymap()
{
    for (const DefaultBinding& d : kDefaults)
        setBinding(d.action, d.keys);
    for (int i = 0; i < kPadCount; ++i)
        setBinding("pad" + std::to_string(i), kPadDefaults[i]);
}

uint16_t Keymap::scancodeFromName(const std::string& name)
{
    const std::string u = upper(name);
    for (const KeyName& k : kKeyNames)
        if (u == k.name)
            return k.code;
    for (const KeyName& k : kAliases)
        if (u == k.name)
            return k.code;
    return 0;
}

const char* Keymap::nameFromScancode(uint16_t scancode)
{
    for (const KeyName& k : kKeyNames)
        if (k.code == scancode)
            return k.name;
    return nullptr;
}

std::string Keymap::keyLabel(uint16_t scancode)
{
    for (const KeyName& k : kKeyNames)
        if (k.code == scancode)
            return k.label;
    return "";
}

bool Keymap::parseChord(const std::string& text, KeyChord& out)
{
    KeyChord chord;
    std::string rest = upper(text);
    for (;;)
    {
        const size_t plus = rest.find('+');
        // "KP_PLUS" has no '+'; a trailing '+' alone is not a key name we accept.
        if (plus == std::string::npos || plus == 0)
            break;
        const std::string mod = rest.substr(0, plus);
        if (mod == "CTRL" || mod == "CONTROL")
            chord.mods |= kModCtrl;
        else if (mod == "ALT" || mod == "OPTION")
            chord.mods |= kModAlt;
        else if (mod == "GUI" || mod == "CMD" || mod == "SUPER" || mod == "WIN")
            chord.mods |= kModGui;
        else
            return false; // SHIFT+ is not allowed: Shift is the tracker's button
        rest = rest.substr(plus + 1);
    }
    chord.scancode = scancodeFromName(rest);
    if (chord.scancode == 0)
        return false;
    out = chord;
    return true;
}

std::string Keymap::chordName(KeyChord chord)
{
    const char* name = nameFromScancode(chord.scancode);
    if (name == nullptr)
        return "";
    std::string s;
    if (chord.mods & kModCtrl)
        s += "CTRL+";
    if (chord.mods & kModAlt)
        s += "ALT+";
    if (chord.mods & kModGui)
        s += "GUI+";
    return s + name;
}

void Keymap::bind(const KeyAction& action, KeyChord chord)
{
    // A chord does one thing per layer: pads live in their own layer, everything else shares the main one.
    const bool isPad = action.kind == ActionKind::kPad;
    bindings.erase(std::remove_if(bindings.begin(), bindings.end(),
                                  [&](const Binding& b) {
                                      return b.chord == chord && (b.action.kind == ActionKind::kPad) == isPad;
                                  }),
                   bindings.end());
    bindings.push_back({ chord, action });
}

void Keymap::unbindAction(const KeyAction& action)
{
    bindings.erase(std::remove_if(bindings.begin(), bindings.end(),
                                  [&](const Binding& b) { return b.action == action; }),
                   bindings.end());
}

bool Keymap::setBinding(const std::string& actionName, const std::string& value)
{
    const ActionInfo* info = findAction(actionName);
    if (info == nullptr)
    {
        PLOG_W(kTag, "[keys] unknown action '%s'", actionName.c_str());
        return false;
    }
    unbindAction(info->action);
    bool ok = true;
    for (const std::string& token : splitTokens(value))
    {
        if (iequals(token, "none"))
            continue;
        KeyChord chord;
        if (!parseChord(token, chord))
        {
            PLOG_W(kTag, "[keys] %s: unknown key '%s'", info->name, token.c_str());
            ok = false;
            continue;
        }
        if ((info->action.kind == ActionKind::kPad || info->action.kind == ActionKind::kLayer) && chord.mods != 0)
        {
            PLOG_W(kTag, "[keys] %s: '%s' - pads and layer keys take a single key without modifiers",
                   info->name, token.c_str());
            ok = false;
            continue;
        }
        bind(info->action, chord);
    }
    return ok;
}

int Keymap::load(const PortConfig& config)
{
    int problems = 0;
    for (const std::string& key : config.ini().keys("keys"))
    {
        if (iequals(key, "encoder_repeat_delay") || iequals(key, "encoder_repeat_rate") ||
            iequals(key, "encoder_repeat_max_rate") || iequals(key, "encoder_repeat_ramp") ||
            iequals(key, "encoder_big_step") || iequals(key, "encoder_big_repeat_rate"))
            continue;
        if (!setBinding(key, config.getString("keys", key.c_str())))
            ++problems;
    }
    auto num = [&](const char* key, int& out, int lo, int hi) {
        const long v = config.getInt("keys", key, out);
        out = static_cast<int>(std::clamp<long>(v, lo, hi));
    };
    num("encoder_repeat_delay", encoderRepeatDelayMs, 50, 5000);
    num("encoder_repeat_rate", encoderRepeatRate, 1, 100);
    num("encoder_repeat_max_rate", encoderRepeatMaxRate, 1, 200);
    num("encoder_repeat_ramp", encoderRepeatRampMs, 0, 20000);
    num("encoder_big_step", encoderBigStep, 1, 1000);
    num("encoder_big_repeat_rate", encoderBigRepeatRate, 1, 100);
    encoderRepeatMaxRate = std::max(encoderRepeatMaxRate, encoderRepeatRate);
    return problems;
}

KeyAction Keymap::mainAction(KeyChord chord) const
{
    for (const Binding& b : bindings)
        if (b.action.kind != ActionKind::kPad && b.chord == chord)
            return b.action;
    return {};
}

int Keymap::padForKey(uint16_t scancode) const
{
    for (const Binding& b : bindings)
        if (b.action.kind == ActionKind::kPad && b.chord.scancode == scancode)
            return b.action.value;
    return -1;
}

uint16_t Keymap::layerKey(LayerKey which) const
{
    for (const Binding& b : bindings)
        if (b.action.kind == ActionKind::kLayer && b.action.value == which)
            return b.chord.scancode;
    return 0;
}

std::vector<KeyChord> Keymap::keysFor(const KeyAction& action) const
{
    std::vector<KeyChord> out;
    for (const Binding& b : bindings)
        if (b.action == action)
            out.push_back(b.chord);
    return out;
}

std::string Keymap::keysText(const KeyAction& action, const char* separator) const
{
    std::string s;
    for (const KeyChord& c : keysFor(action))
    {
        if (!s.empty())
            s += separator;
        s += chordName(c);
    }
    return s;
}

} // namespace polypi
