// CoreMIDI backend (macOS): client "PolyPI" with an input and an output port, and - with virtualPort - a
// virtual source and destination "PolyPI" that other programs (a DAW, MIDI Monitor) can use.
//  - Devices: CoreMIDI's sources and destinations, grouped back into devices by their entity (the in and
//    out of one USB device share it); endpoints without an entity (other programs' virtual ports) are
//    paired by name. Offline endpoints (an unplugged device CoreMIDI still remembers) are left out, and so
//    are our own virtual endpoints.
//  - Stable id: "<name>@cm-<kMIDIPropertyUniqueID>" of the entity (or of the endpoint). CoreMIDI keeps the
//    unique id of a device across reconnects and sockets.
//  - Input: MIDIPortConnectSource for the ports the router listens to; messages arrive on CoreMIDI's own
//    thread as Universal MIDI Packets (MIDI 1.0 protocol) and are turned back into MIDI 1.0 bytes.
//    Anything sent to our virtual destination comes with handle 0 (a program connected to our port).
//  - Output: MIDISendEventList to the device, MIDIReceivedEventList on our virtual source.
//  - Hot plug: the client's notifications (object added/removed, property changed for "offline") arrive
//    on the run loop that was current when the process created its first CoreMIDI client, so the backend
//    creates its client on a thread with its own CFRunLoop. It must be the process's first client (in
//    polypi it is the only one).
#include "midi/MidiBackend.h"

#include "platform/Log.h"

#if defined(__APPLE__)

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>

#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>

namespace polypi
{
namespace midi
{
namespace
{
const char* kTag = "midi";
constexpr uint32_t kVirtualHandle = 0xFFFF0000u;

std::string cfString(CFStringRef s)
{
    if (s == nullptr)
        return {};
    char buf[256];
    if (!CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8))
        buf[0] = 0;
    return buf;
}

std::string stringProperty(MIDIObjectRef obj, CFStringRef key)
{
    CFStringRef s = nullptr;
    if (MIDIObjectGetStringProperty(obj, key, &s) != noErr || s == nullptr)
        return {};
    std::string out = cfString(s);
    CFRelease(s);
    return out;
}

SInt32 intProperty(MIDIObjectRef obj, CFStringRef key, SInt32 fallback = 0)
{
    SInt32 v = fallback;
    if (MIDIObjectGetIntegerProperty(obj, key, &v) != noErr)
        return fallback;
    return v;
}

// Bytes of a MIDI 1.0 message with this status byte (0: not a message we pass on, e.g. SysEx).
size_t messageBytes(uint8_t status)
{
    if (status < 0x80)
        return 0;
    if (status < 0xF0)
        return (status & 0xF0) == 0xC0 || (status & 0xF0) == 0xD0 ? 2 : 3;
    switch (status)
    {
    case 0xF1: case 0xF3: return 2;
    case 0xF2: return 3;
    case 0xF6: case 0xF8: case 0xFA: case 0xFB: case 0xFC: case 0xFE: case 0xFF: return 1;
    default: return 0; // SysEx and undefined
    }
}

// Words of a Universal MIDI Packet by its message type (the top 4 bits of the first word).
unsigned umpWords(uint32_t first)
{
    static const unsigned kWords[16] = { 1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4 };
    return kWords[first >> 28];
}

struct Device
{
    std::string id, name;
    MIDIEndpointRef source = 0;      // it sends to us
    MIDIEndpointRef destination = 0; // it takes from us
};

class CoreMidiBackend final : public Backend
{
  public:
    explicit CoreMidiBackend(bool virtualPort) : wantVirtual(virtualPort) {}
    ~CoreMidiBackend() override { stop(); }

    const char* name() const override { return "coremidi"; }

    std::string description() const override
    {
        return wantVirtual ? "CoreMIDI, client \"PolyPI\" (virtual port \"PolyPI\" for other programs)"
                           : "CoreMIDI, client \"PolyPI\"";
    }

    bool start(Listener& l) override
    {
        listener = &l;
        std::unique_lock<std::mutex> lock(startMutex);
        thread = std::thread([this] { notifyThread(); });
        startCv.wait(lock, [this] { return startDone; });
        if (!startOk)
        {
            thread.join();
            return false;
        }
        PLOG_I(kTag, "CoreMIDI client \"PolyPI\"%s", wantVirtual ? " with a virtual port" : "");
        return true;
    }

    void stop() override
    {
        if (!thread.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock(startMutex);
            stopping = true;
            if (loop != nullptr)
                CFRunLoopStop(loop);
        }
        thread.join();
        std::lock_guard<std::mutex> lock(mutex);
        if (virtualSource != 0)
            MIDIEndpointDispose(virtualSource);
        if (virtualDestination != 0)
            MIDIEndpointDispose(virtualDestination);
        if (client != 0)
            MIDIClientDispose(client); // disposes its ports too
        virtualSource = virtualDestination = 0;
        client = inPort = outPort = 0;
        byHandle.clear();
    }

    std::vector<PortInfo> ports() override
    {
        std::vector<PortInfo> out;
        std::lock_guard<std::mutex> lock(mutex);
        if (client == 0)
            return out;
        if (wantVirtual)
            out.push_back({ kVirtualHandle, "virtual:PolyPI", "PolyPI port (programs)", true, true, true });
        std::map<std::string, Device> devices; // by id, in a stable order
        auto add = [&](MIDIEndpointRef ep, bool isSource) {
            if (ep == virtualSource || ep == virtualDestination || intProperty(ep, kMIDIPropertyOffline) != 0)
                return;
            MIDIEntityRef entity = 0;
            const bool hasEntity = MIDIEndpointGetEntity(ep, &entity) == noErr && entity != 0;
            std::string name = stringProperty(ep, kMIDIPropertyDisplayName);
            if (name.empty())
                name = stringProperty(ep, kMIDIPropertyName);
            // One id for the in and out of a device: the entity's; for loose endpoints the name pairs them.
            char uid[16];
            if (hasEntity)
                std::snprintf(uid, sizeof(uid), "%08x", static_cast<unsigned>(intProperty(entity, kMIDIPropertyUniqueID)));
            const std::string key = hasEntity ? std::string(uid) : "name:" + name;
            Device& d = devices[key];
            if (d.id.empty())
            {
                if (!hasEntity)
                    std::snprintf(uid, sizeof(uid), "%08x", static_cast<unsigned>(intProperty(ep, kMIDIPropertyUniqueID)));
                d.id = name + "@cm-" + uid;
                d.name = name;
            }
            (isSource ? d.source : d.destination) = ep;
        };
        for (ItemCount i = 0, n = MIDIGetNumberOfSources(); i < n; ++i)
            add(MIDIGetSource(i), true);
        for (ItemCount i = 0, n = MIDIGetNumberOfDestinations(); i < n; ++i)
            add(MIDIGetDestination(i), false);

        std::map<uint32_t, Device> table;
        for (auto& [key, d] : devices)
        {
            uint32_t& h = handleOfId[d.id]; // the same handle for a device while the program runs
            if (h == 0)
                h = nextHandle++;
            PortInfo info;
            info.handle = h;
            info.id = d.id;
            info.name = d.name;
            info.input = d.source != 0;
            info.output = d.destination != 0;
            out.push_back(info);
            table[h] = d;
        }
        // Keep listening to sources that are still there; a vanished one is gone from CoreMIDI anyway.
        for (auto it = listening.begin(); it != listening.end();)
        {
            auto t = table.find(it->first);
            if (t == table.end() || t->second.source != it->second)
                it = listening.erase(it);
            else
                ++it;
        }
        byHandle = std::move(table);
        return out;
    }

    void setListening(uint32_t handle, bool on) override
    {
        if (handle == kVirtualHandle)
            return; // programs send to our virtual destination themselves
        std::lock_guard<std::mutex> lock(mutex);
        auto d = byHandle.find(handle);
        if (inPort == 0 || d == byHandle.end() || d->second.source == 0)
            return;
        const MIDIEndpointRef src = d->second.source;
        const bool already = listening.count(handle) != 0;
        if (on && !already)
        {
            const OSStatus err = MIDIPortConnectSource(inPort, src, reinterpret_cast<void*>(static_cast<uintptr_t>(handle)));
            if (err == noErr)
                listening[handle] = src;
            else
                PLOG_W(kTag, "cannot listen to %s (CoreMIDI error %d)", d->second.name.c_str(), static_cast<int>(err));
        }
        else if (!on && already)
        {
            MIDIPortDisconnectSource(inPort, src);
            listening.erase(handle);
        }
    }

    bool send(uint32_t handle, const uint8_t* msg, size_t len) override
    {
        if (len == 0)
            return false;
        const size_t need = messageBytes(msg[0]);
        if (need == 0 || len < need)
            return false;
        // One MIDI 1.0 message as a UMP word: type 1 (system) or 2 (channel voice), group 0.
        const uint32_t type = msg[0] >= 0xF0 ? 0x1u : 0x2u;
        const uint32_t word = (type << 28) | (uint32_t(msg[0]) << 16) | (need > 1 ? uint32_t(msg[1] & 0x7F) << 8 : 0) |
                              (need > 2 ? uint32_t(msg[2] & 0x7F) : 0);
        MIDIEventList list;
        MIDIEventPacket* pkt = MIDIEventListInit(&list, kMIDIProtocol_1_0);
        pkt = MIDIEventListAdd(&list, sizeof(list), pkt, 0, 1, &word); // timestamp 0: now
        if (pkt == nullptr)
            return false;
        std::lock_guard<std::mutex> lock(mutex);
        OSStatus err;
        if (handle == kVirtualHandle)
        {
            if (virtualSource == 0)
                return false;
            err = MIDIReceivedEventList(virtualSource, &list);
        }
        else
        {
            auto d = byHandle.find(handle);
            if (outPort == 0 || d == byHandle.end() || d->second.destination == 0)
                return false;
            err = MIDISendEventList(outPort, d->second.destination, &list);
        }
        if (err != noErr && ++sendErrors <= 5)
            PLOG_W(kTag, "send failed (CoreMIDI error %d)", static_cast<int>(err));
        return err == noErr;
    }

  private:
    // Created and run here: the client's notifications come on this thread's run loop.
    void notifyThread()
    {
        bool ok = setUp();
        {
            std::lock_guard<std::mutex> lock(startMutex);
            loop = ok ? CFRunLoopGetCurrent() : nullptr;
            startOk = ok;
            startDone = true;
        }
        startCv.notify_all();
        if (!ok)
            return;
        // CFRunLoopRun returns at once without a source; a timer keeps the loop alive until stop().
        CFRunLoopTimerRef keepAlive = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent() + 3600, 3600, 0, 0,
                                                           [](CFRunLoopTimerRef, void*) {}, nullptr);
        CFRunLoopAddTimer(CFRunLoopGetCurrent(), keepAlive, kCFRunLoopDefaultMode);
        for (;;)
        {
            {
                std::lock_guard<std::mutex> lock(startMutex);
                if (stopping)
                    break;
            }
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
        }
        CFRunLoopTimerInvalidate(keepAlive);
        CFRelease(keepAlive);
    }

    bool setUp()
    {
        std::lock_guard<std::mutex> lock(mutex);
        OSStatus err = MIDIClientCreateWithBlock(CFSTR("PolyPI"), &client, ^(const MIDINotification* n) {
          if (n->messageID != kMIDIMsgIOError && listener != nullptr)
              listener->portsChanged();
        });
        if (err != noErr)
        {
            PLOG_W(kTag, "CoreMIDI client not created (error %d): MIDI off", static_cast<int>(err));
            client = 0;
            return false;
        }
        auto receive = ^(const MIDIEventList* list, void* refCon) {
          deliver(list, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(refCon)));
        };
        err = MIDIInputPortCreateWithProtocol(client, CFSTR("PolyPI in"), kMIDIProtocol_1_0, &inPort, receive);
        if (err == noErr)
            err = MIDIOutputPortCreate(client, CFSTR("PolyPI out"), &outPort);
        if (err == noErr && wantVirtual)
        {
            err = MIDISourceCreateWithProtocol(client, CFSTR("PolyPI"), kMIDIProtocol_1_0, &virtualSource);
            if (err == noErr)
                err = MIDIDestinationCreateWithProtocol(client, CFSTR("PolyPI"), kMIDIProtocol_1_0, &virtualDestination,
                                                        ^(const MIDIEventList* list, void*) { deliver(list, 0); });
        }
        if (err != noErr)
        {
            PLOG_W(kTag, "CoreMIDI ports not created (error %d): MIDI off", static_cast<int>(err));
            MIDIClientDispose(client);
            client = inPort = outPort = virtualSource = virtualDestination = 0;
            return false;
        }
        return true;
    }

    // CoreMIDI's receive thread: UMP words -> MIDI 1.0 messages for the router.
    void deliver(const MIDIEventList* list, uint32_t handle)
    {
        const MIDIEventPacket* pkt = &list->packet[0];
        for (UInt32 p = 0; p < list->numPackets; ++p)
        {
            for (UInt32 i = 0; i < pkt->wordCount;)
            {
                const uint32_t w = pkt->words[i];
                const unsigned type = w >> 28;
                if (type == 0x1 || type == 0x2)
                {
                    const uint8_t bytes[3] = { uint8_t(w >> 16), uint8_t((w >> 8) & 0x7F), uint8_t(w & 0x7F) };
                    const size_t n = messageBytes(bytes[0]);
                    if (n > 0)
                        listener->received(handle, bytes, n);
                }
                i += umpWords(w); // SysEx (type 3) and others are skipped
            }
            pkt = MIDIEventPacketNext(pkt);
        }
    }

    const bool wantVirtual;
    Listener* listener = nullptr;
    std::mutex mutex; // CoreMIDI objects and the device table
    MIDIClientRef client = 0;
    MIDIPortRef inPort = 0, outPort = 0;
    MIDIEndpointRef virtualSource = 0, virtualDestination = 0;
    std::map<uint32_t, Device> byHandle;
    std::map<std::string, uint32_t> handleOfId;
    std::map<uint32_t, MIDIEndpointRef> listening;
    uint32_t nextHandle = 1;
    int sendErrors = 0;

    std::mutex startMutex;
    std::condition_variable startCv;
    bool startDone = false, startOk = false, stopping = false;
    CFRunLoopRef loop = nullptr;
    std::thread thread;
};
} // namespace

std::unique_ptr<Backend> createCoreMidiBackend(bool virtualPort)
{
    return std::make_unique<CoreMidiBackend>(virtualPort);
}

bool coreMidiAvailable()
{
    return true;
}
} // namespace midi
} // namespace polypi

#else // not macOS

namespace polypi
{
namespace midi
{
std::unique_ptr<Backend> createCoreMidiBackend(bool)
{
    return nullptr;
}

bool coreMidiAvailable()
{
    return false;
}
} // namespace midi
} // namespace polypi

#endif
