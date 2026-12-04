#include "midi/MidiRouter.h"

#include "platform/Log.h"
#include "midi/MidiTime.h"
#include "config/PortConfig.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <sched.h>
#include <sstream>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#endif

namespace polypi
{
namespace midi
{
namespace
{
const char* kTag = "midi";
const char* kSection = "midi";
// The same realtime byte on both tracker ports within this window is one pulse.
constexpr int64_t kRealtimeDedupNs = 2'000'000;

// The id without the socket: "name:port@usb-1-1.2" -> "name:port".
std::string nameKey(const std::string& id)
{
    const size_t at = id.rfind('@'); // "@usb-<socket>" (ALSA), "@cm-<unique id>" (CoreMIDI)
    return at == std::string::npos ? id : id.substr(0, at);
}

uint8_t messageLength(uint8_t status)
{
    if (status < 0x80)
        return 0;
    if (status < 0xF0)
    {
        const uint8_t t = status & 0xF0;
        return (t == 0xC0 || t == 0xD0) ? 2 : 3;
    }
    switch (status)
    {
    case 0xF1:
    case 0xF3: return 2;
    case 0xF2: return 3;
    case 0xF0:
    case 0xF7: return 0; // SysEx: not routed
    default: return 1;
    }
}

bool isTransport(uint8_t status)
{
    return status == 0xF8 || status == 0xFA || status == 0xFB || status == 0xFC || status == 0xF2;
}

std::string outText(uint8_t ports)
{
    std::string s;
    if (ports & portBit(kUsbPort))
        s = "usb";
    if (ports & portBit(kDinPort))
        s += s.empty() ? "din" : " din";
    return s.empty() ? "none" : s;
}

uint8_t parseOut(const std::string& v)
{
    uint8_t ports = 0;
    std::string w;
    std::istringstream in(v);
    while (in >> w)
    {
        for (char& c : w)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        while (!w.empty() && (w.back() == ',' || w.back() == '+'))
            w.pop_back();
        if (w == "usb")
            ports |= portBit(kUsbPort);
        else if (w == "din" || w == "jack" || w == "uart")
            ports |= portBit(kDinPort);
    }
    return ports;
}
} // namespace

const char* toString(InMode m)
{
    switch (m)
    {
    case InMode::kOff: return "off";
    case InMode::kUsb: return "usb";
    case InMode::kDin: return "din";
    }
    return "off";
}

bool parseInMode(const std::string& s, InMode& out)
{
    if (s == "off" || s == "no" || s == "none") out = InMode::kOff;
    else if (s == "usb" || s == "on" || s == "yes") out = InMode::kUsb;
    else if (s == "din" || s == "jack" || s == "uart") out = InMode::kDin;
    else return false;
    return true;
}

Router::Router() = default;

Router::~Router()
{
    stop();
}

// ---------------------------------------------------------------- config

void Router::load(PortConfig* cfg)
{
    std::lock_guard<std::mutex> lock(mutex);
    config = cfg;
    if (config == nullptr)
        return;
    const IniFile& ini = config->ini();
    for (const std::string& key : ini.keys(kSection))
    {
        if (key.rfind("device", 0) != 0 || key.find('.') != std::string::npos)
            continue;
        const int n = std::atoi(key.c_str() + 6);
        const std::string id = ini.get(kSection, key).value_or("");
        if (n <= 0 || id.empty() || findByNumber(n) != nullptr || findById(id) != nullptr)
            continue;
        auto d = std::make_unique<Device>();
        d->id = id;
        d->number = n;
        const std::string prefix = key + ".";
        d->name = ini.get(kSection, prefix + "name").value_or(nameKey(id));
        if (auto v = ini.get(kSection, prefix + "in"); v && !parseInMode(*v, d->s.in))
            PLOG_W(kTag, "[midi] %sin: off, usb or din", prefix.c_str());
        if (auto v = ini.get(kSection, prefix + "out"))
            d->s.out = parseOut(*v);
        if (auto v = ini.get(kSection, prefix + "clock"))
            d->s.clock = *v == "on" || *v == "yes" || *v == "true" || *v == "1";
        devs.push_back(std::move(d));
    }
    std::sort(devs.begin(), devs.end(), [](const auto& a, const auto& b) { return a->number < b->number; });
    for (int ch = 0; ch < 16; ++ch)
    {
        channelTable[ch].clear();
        const std::string v = ini.get(kSection, "ch" + std::to_string(ch + 1)).value_or("");
        std::istringstream in(v);
        std::string w;
        while (in >> w)
        {
            const int n = std::atoi(w.c_str());
            if (n > 0 && findByNumber(n) != nullptr)
                channelTable[ch].push_back(n);
        }
    }
    const std::string m = ini.get(kSection, "clock_master").value_or("none");
    master = std::atoi(m.c_str());
    if (findByNumber(master) == nullptr)
        master = 0;
    recomputeChannels();
    if (!devs.empty())
        PLOG_I(kTag, "%zu known MIDI device(s) in %s", devs.size(), config->path().c_str());
}

void Router::update()
{
    if (saveNeeded.exchange(false))
        saveConfig();
}

// Main thread only (PortConfig is not shared with other threads): a snapshot of the settings under the
// lock, the file written outside it (an SD card write must not stall the audio thread's send()).
void Router::saveConfig()
{
    if (config == nullptr)
        return;
    struct Saved
    {
        int number;
        std::string id, name;
        DeviceSettings s;
    };
    std::vector<Saved> list;
    std::array<std::vector<int>, 16> channels;
    int masterNumber = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& d : devs)
            list.push_back({ d->number, d->id, d->name, d->s });
        channels = channelTable;
        masterNumber = master;
    }
    IniFile& ini = config->ini();
    for (const std::string& key : ini.keys(kSection))
    {
        if (key.rfind("device", 0) != 0)
            continue;
        const int n = std::atoi(key.c_str() + 6);
        if (std::none_of(list.begin(), list.end(), [n](const Saved& v) { return v.number == n; }))
            ini.remove(kSection, key);
    }
    for (const Saved& d : list)
    {
        const std::string key = "device" + std::to_string(d.number);
        ini.set(kSection, key, d.id);
        ini.set(kSection, key + ".name", d.name);
        ini.set(kSection, key + ".in", toString(d.s.in));
        ini.set(kSection, key + ".out", outText(d.s.out));
        ini.set(kSection, key + ".clock", d.s.clock ? "on" : "off");
    }
    for (int ch = 0; ch < 16; ++ch)
    {
        const std::string key = "ch" + std::to_string(ch + 1);
        if (channels[ch].empty())
        {
            ini.remove(kSection, key);
            continue;
        }
        std::string v;
        for (int n : channels[ch])
            v += (v.empty() ? "" : " ") + std::to_string(n);
        ini.set(kSection, key, v);
    }
    // PortConfig::set saves the whole file (keeping comments); the other keys are already in the ini.
    if (!config->set(kSection, "clock_master", masterNumber > 0 ? std::to_string(masterNumber) : "none"))
        PLOG_W(kTag, "cannot save [midi] to %s", config->path().c_str());
}

// ---------------------------------------------------------------- lifetime

bool Router::start(std::unique_ptr<Backend> backend)
{
    if (isRunning.load() || backend == nullptr)
        return false;
    be = std::move(backend);
    if (!be->start(*this))
    {
        be.reset();
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(outMutex);
        stopping = false;
    }
    isRunning = true;
    rescan();
    thread = std::thread([this] { outputThread(); });
    PLOG_I(kTag, "MIDI: %s", be->description().c_str());
    return true;
}

void Router::stop()
{
    if (!isRunning.load())
        return;
    panic();
    flush(300);
    {
        std::lock_guard<std::mutex> lock(outMutex);
        stopping = true;
    }
    outWake.notify_all();
    if (thread.joinable())
        thread.join();
    be->stop();
    isRunning = false;
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& d : devs)
    {
        d->connected = d->listening = false;
        d->handle = 0;
    }
    connectedCount = 0;
}

std::string Router::backendDescription() const
{
    return be ? be->description() : std::string("off");
}

// ---------------------------------------------------------------- devices

Router::Device* Router::findById(const std::string& id)
{
    for (auto& d : devs)
        if (d->id == id)
            return d.get();
    return nullptr;
}

Router::Device* Router::findByNumber(int number)
{
    if (number <= 0)
        return nullptr;
    for (auto& d : devs)
        if (d->number == number)
            return d.get();
    return nullptr;
}

Router::Device* Router::findConnected(uint32_t handle)
{
    for (auto& d : devs)
        if (d->connected && d->handle == handle)
            return d.get();
    return nullptr;
}

void Router::applyListening(Device& d)
{
    const bool want = d.connected && d.canIn && !d.own && (d.s.in != InMode::kOff || d.number == master);
    if (want != d.listening && be)
    {
        be->setListening(d.handle, want);
        d.listening = want;
    }
}

void Router::recomputeChannels()
{
    for (auto& d : devs)
    {
        uint16_t mask = 0;
        for (int ch = 0; ch < 16; ++ch)
            if (channelTable[ch].empty() ||
                std::find(channelTable[ch].begin(), channelTable[ch].end(), d->number) != channelTable[ch].end())
                mask |= static_cast<uint16_t>(1u << ch);
        d->channelMask = mask;
    }
}

void Router::portsChanged()
{
    {
        std::lock_guard<std::mutex> lock(outMutex);
        rescanRequested = true;
    }
    outWake.notify_all();
}

void Router::rescanNow()
{
    rescan();
}

void Router::rescan()
{
    if (!be)
        return;
    const std::vector<PortInfo> ports = be->ports();
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& d : devs)
        d->seen = false;
    bool save = false;
    for (const PortInfo& p : ports)
    {
        Device* d = findById(p.id);
        if (d != nullptr && d->seen)
            continue; // two ports with one id: keep the first
        if (d == nullptr)
        {
            // Same device in another socket: the first absent one with the same name takes it.
            const std::string key = nameKey(p.id);
            for (auto& c : devs)
                if (!c->connected && !c->seen && nameKey(c->id) == key && findById(p.id) == nullptr)
                {
                    bool idTaken = false;
                    for (const PortInfo& q : ports)
                        idTaken |= q.id == c->id;
                    if (!idTaken)
                    {
                        d = c.get();
                        PLOG_I(kTag, "%s moved: %s -> %s", d->name.c_str(), d->id.c_str(), p.id.c_str());
                        d->id = p.id;
                        save = true;
                        break;
                    }
                }
        }
        if (d == nullptr)
        {
            auto nd = std::make_unique<Device>();
            nd->id = p.id;
            int n = 1;
            while (findByNumber(n) != nullptr)
                ++n;
            nd->number = n;
            d = nd.get();
            devs.push_back(std::move(nd));
            save = true;
        }
        d->seen = true;
        if (d->name != p.name)
        {
            d->name = p.name;
            save = true;
        }
        const bool wasConnected = d->connected;
        if (wasConnected && d->handle != p.handle)
        {
            d->listening = false; // a new incarnation of the port
            d->notesOn = {};
        }
        d->handle = p.handle;
        d->canIn = p.input;
        d->canOut = p.output;
        d->own = p.own;
        d->connected = true;
        if (!wasConnected)
            PLOG_I(kTag, "device %d connected: %s [%s]%s%s", d->number, d->name.c_str(), d->id.c_str(),
                   p.input ? " in" : "", p.output ? " out" : "");
    }
    int connected = 0;
    for (auto& d : devs)
    {
        if (!d->seen && d->connected)
        {
            PLOG_I(kTag, "device %d disconnected: %s", d->number, d->name.c_str());
            d->connected = false;
            d->listening = false;
            d->handle = 0;
            d->notesOn = {};
        }
        applyListening(*d);
        if (d->connected && !d->own)
            ++connected;
    }
    std::sort(devs.begin(), devs.end(), [](const auto& a, const auto& b) { return a->number < b->number; });
    recomputeChannels();
    connectedCount = connected;
    if (save)
        saveNeeded = true; // written by the main thread (update())
    bump();
}

std::vector<DeviceInfo> Router::devices()
{
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<DeviceInfo> out;
    for (auto& d : devs)
    {
        DeviceInfo i;
        i.id = d->id;
        i.name = d->name;
        i.number = d->number;
        i.connected = d->connected;
        i.canIn = d->canIn;
        i.canOut = d->canOut;
        i.own = d->own;
        i.settings = d->s;
        i.clockMaster = d->number == master;
        i.inCount = d->inCount;
        i.outCount = d->outCount;
        i.lastInNs = d->lastInNs;
        i.lastOutNs = d->lastOutNs;
        out.push_back(std::move(i));
    }
    return out;
}

void Router::setIn(const std::string& id, InMode mode)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (Device* d = findById(id))
    {
        d->s.in = mode;
        applyListening(*d);
        bump();
        saveNeeded = true;
    }
}

void Router::setOut(const std::string& id, uint8_t ports)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (Device* d = findById(id))
    {
        d->s.out = ports & (portBit(kUsbPort) | portBit(kDinPort));
        bump();
        saveNeeded = true;
    }
}

void Router::setClock(const std::string& id, bool on)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (Device* d = findById(id))
    {
        d->s.clock = on;
        bump();
        saveNeeded = true;
    }
}

void Router::setClockMaster(const std::string& id)
{
    std::lock_guard<std::mutex> lock(mutex);
    Device* d = id.empty() ? nullptr : findById(id);
    Device* old = findByNumber(master);
    master = d != nullptr ? d->number : 0;
    if (old != nullptr)
        applyListening(*old);
    if (d != nullptr)
        applyListening(*d);
    bump();
    saveNeeded = true;
}

std::string Router::clockMaster()
{
    std::lock_guard<std::mutex> lock(mutex);
    Device* d = findByNumber(master);
    return d != nullptr ? d->id : std::string();
}

std::vector<std::string> Router::channelDevices(int channel)
{
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<std::string> out;
    if (channel < 1 || channel > 16)
        return out;
    for (int n : channelTable[channel - 1])
        if (Device* d = findByNumber(n))
            out.push_back(d->id);
    return out;
}

void Router::setChannelDevices(int channel, const std::vector<std::string>& ids)
{
    if (channel < 1 || channel > 16)
        return;
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<int>& list = channelTable[channel - 1];
    list.clear();
    for (const std::string& id : ids)
        if (Device* d = findById(id))
            list.push_back(d->number);
    std::sort(list.begin(), list.end());
    recomputeChannels();
    bump();
    saveNeeded = true;
}

bool Router::forget(const std::string& id)
{
    std::lock_guard<std::mutex> lock(mutex);
    auto it = std::find_if(devs.begin(), devs.end(), [&](const auto& d) { return d->id == id; });
    if (it == devs.end() || (*it)->connected)
        return false;
    const int n = (*it)->number;
    devs.erase(it);
    for (auto& list : channelTable)
        list.erase(std::remove(list.begin(), list.end(), n), list.end());
    if (master == n)
        master = 0;
    recomputeChannels();
    bump();
    saveNeeded = true;
    return true;
}

// ---------------------------------------------------------------- output

void Router::enqueueRaw(uint32_t handle, const uint8_t* msg, uint8_t len, int64_t due)
{
    OutEvent ev;
    ev.handle = handle;
    ev.due = due;
    ev.len = len;
    std::copy(msg, msg + len, ev.bytes);
    {
        std::lock_guard<std::mutex> lock(outMutex);
        // Sorted by due time; equal times keep their order (a note-off before the next note-on).
        auto it = outQueue.end();
        while (it != outQueue.begin() && std::prev(it)->due > due)
            --it;
        outQueue.insert(it, ev);
    }
    outWake.notify_one();
}

void Router::enqueue(Device& d, const uint8_t* msg, uint8_t len, int64_t due)
{
    const uint8_t type = msg[0] & 0xF0;
    if (type == 0x90 && len == 3 && msg[2] > 0)
        d.notesOn[msg[0] & 0x0F].set(msg[1] & 0x7F);
    else if ((type == 0x80 || type == 0x90) && len == 3)
        d.notesOn[msg[0] & 0x0F].reset(msg[1] & 0x7F);
    ++d.outCount;
    d.lastOutNs = nowNs();
    outTotal.fetch_add(1, std::memory_order_relaxed);
    enqueueRaw(d.handle, msg, len, due);
}

void Router::send(TrackerPort from, const uint8_t* msg, size_t len)
{
    if (!isRunning.load(std::memory_order_relaxed) || len == 0)
        return;
    const uint8_t status = msg[0];
    const uint8_t need = messageLength(status);
    if (need == 0 || len < need)
        return;
    const int64_t due = eventDueNs();
    std::lock_guard<std::mutex> lock(mutex);
    if (status >= 0xF0)
    {
        if (!isTransport(status) && status != 0xFE && status != 0xFF)
            return;
        for (auto& dp : devs)
        {
            Device& d = *dp;
            if (!d.connected || !d.canOut || !d.s.clock)
                continue;
            if (status != 0xF2 && d.lastRt == status && d.lastRtPort != from && std::llabs(due - d.lastRtNs) < kRealtimeDedupNs)
                continue; // the same pulse, sent by the firmware on its other port too
            d.lastRt = status;
            d.lastRtPort = from;
            d.lastRtNs = due;
            enqueue(d, msg, need, due);
        }
        return;
    }
    const uint16_t channelBit = static_cast<uint16_t>(1u << (status & 0x0F));
    for (auto& dp : devs)
    {
        Device& d = *dp;
        if (d.connected && d.canOut && (d.s.out & portBit(from)) && (d.channelMask & channelBit))
            enqueue(d, msg, need, due);
    }
}

void Router::panic()
{
    if (!isRunning.load())
        return;
    const int64_t due = nowNs();
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& dp : devs)
    {
        Device& d = *dp;
        if (!d.connected || !d.canOut)
            continue;
        for (int ch = 0; ch < 16; ++ch)
        {
            for (int note = 0; note < 128; ++note)
                if (d.notesOn[ch].test(note))
                {
                    const uint8_t off[3] = { static_cast<uint8_t>(0x80 | ch), static_cast<uint8_t>(note), 0 };
                    enqueueRaw(d.handle, off, 3, due);
                }
            d.notesOn[ch].reset();
            const uint8_t sustainOff[3] = { static_cast<uint8_t>(0xB0 | ch), 64, 0 };
            const uint8_t allSoundOff[3] = { static_cast<uint8_t>(0xB0 | ch), 120, 0 };
            const uint8_t allNotesOff[3] = { static_cast<uint8_t>(0xB0 | ch), 123, 0 };
            enqueueRaw(d.handle, sustainOff, 3, due);
            enqueueRaw(d.handle, allSoundOff, 3, due);
            enqueueRaw(d.handle, allNotesOff, 3, due);
        }
        d.lastOutNs = nowNs();
    }
    PLOG_I(kTag, "panic: all notes off");
}

void Router::setupThread()
{
#if defined(__linux__)
    pthread_setname_np(pthread_self(), "polypi-midi");
    const int prio = rtPriority < 0 ? 72 : rtPriority;
    if (prio == 0)
        return;
    sched_param sp{};
    sp.sched_priority = std::clamp(prio, sched_get_priority_min(SCHED_FIFO), sched_get_priority_max(SCHED_FIFO));
    const int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (err == 0)
        PLOG_I(kTag, "output thread: SCHED_FIFO %d", sp.sched_priority);
    else
        PLOG_W(kTag, "no real-time priority for the MIDI thread (%s): clock jitter under load", std::strerror(err));
#elif defined(__APPLE__)
    pthread_setname_np("polypi-midi");
    if (rtPriority == 0)
        return;
    // Wakes up for single events: little CPU, but on time (a default thread's timers are coalesced by
    // milliseconds, which is clock jitter).
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    auto toAbs = [&](double ns) { return static_cast<uint32_t>(ns * tb.denom / tb.numer); };
    thread_time_constraint_policy_data_t policy;
    policy.period = toAbs(1'000'000.0);
    policy.computation = toAbs(100'000.0);
    policy.constraint = toAbs(500'000.0);
    policy.preemptible = 1;
    if (thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                          reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT) != KERN_SUCCESS)
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}

void Router::outputThread()
{
    setupThread();
    std::unique_lock<std::mutex> lock(outMutex);
    while (!stopping)
    {
        if (rescanRequested)
        {
            rescanRequested = false;
            lock.unlock();
            rescan();
            lock.lock();
            continue;
        }
        if (outQueue.empty())
        {
            outWake.wait(lock);
            continue;
        }
        const int64_t now = nowNs();
        const int64_t due = outQueue.front().due;
        if (due > now + 100'000) // more than 0.1 ms ahead: sleep until then (or a new event)
        {
            outWake.wait_until(lock, std::chrono::steady_clock::time_point(std::chrono::nanoseconds(due)));
            continue;
        }
        const OutEvent ev = outQueue.front();
        outQueue.pop_front();
        ++inFlight;
        lock.unlock();
        be->send(ev.handle, ev.bytes, ev.len);
        const int64_t lateNs = nowNs() - ev.due;
        lock.lock();
        --inFlight;
        ++late.sent;
        late.maxLateNs = std::max(late.maxLateNs, lateNs);
        if (lateNs > 1'000'000)
            ++late.lateOver1ms;
        if (outQueue.empty() && inFlight == 0)
            outWake.notify_all(); // flush()
    }
}

bool Router::flush(int timeoutMs)
{
    if (!isRunning.load())
        return true;
    std::unique_lock<std::mutex> lock(outMutex);
    return outWake.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                            [this] { return (outQueue.empty() && inFlight == 0) || stopping; });
}

// ---------------------------------------------------------------- input

void Router::received(uint32_t handle, const uint8_t* msg, size_t len)
{
    if (len == 0)
        return;
    const uint8_t status = msg[0];
    const uint8_t need = messageLength(status);
    if (need == 0 || len < need)
        return;
    TrackerPort target = kUsbPort;
    {
        std::lock_guard<std::mutex> lock(mutex);
        Device* d = findConnected(handle);
        if (d == nullptr || !(d->listening || d->own))
        {
            // Not a device we listen to: a program connected to our own port.
            d = nullptr;
            for (auto& c : devs)
                if (c->connected && c->own)
                    d = c.get();
        }
        if (d == nullptr)
            return;
        if (status >= 0xF0)
        {
            if (!isTransport(status) || d->number != master)
                return;
        }
        else if (d->s.in == InMode::kOff)
            return;
        target = d->s.in == InMode::kDin ? kDinPort : kUsbPort;
        ++d->inCount;
        d->lastInNs = nowNs();
    }
    inTotal.fetch_add(1, std::memory_order_relaxed);
    Message m;
    m.len = need;
    std::copy(msg, msg + need, m.bytes);
    std::lock_guard<std::mutex> lock(inMutex);
    std::deque<Message>& q = inQueue[target];
    if (q.size() >= kInQueueMax)
    {
        if (++droppedIn == 1 || droppedIn % 1000 == 0)
            PLOG_W(kTag, "input queue full (firmware not reading?): %llu dropped", static_cast<unsigned long long>(droppedIn));
        return;
    }
    q.push_back(m);
}

bool Router::readAvailable(TrackerPort port)
{
    std::lock_guard<std::mutex> lock(inMutex);
    return !inQueue[port].empty();
}

bool Router::read(TrackerPort port, Message& out)
{
    std::lock_guard<std::mutex> lock(inMutex);
    if (inQueue[port].empty())
        return false;
    out = inQueue[port].front();
    inQueue[port].pop_front();
    return true;
}

Router::Timing Router::timing()
{
    std::lock_guard<std::mutex> lock(outMutex);
    Timing t = late;
    late.maxLateNs = 0;
    return t;
}

Router::Activity Router::activity() const
{
    Activity a;
    a.enabled = isRunning.load();
    a.connected = connectedCount.load();
    a.in = inTotal.load(std::memory_order_relaxed);
    a.out = outTotal.load(std::memory_order_relaxed);
    return a;
}

} // namespace midi
} // namespace polypi
