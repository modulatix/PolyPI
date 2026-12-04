// The CoreMIDI backend (macOS) against real CoreMIDI: the test makes up "devices" as virtual endpoints of
// a second client in this process — a keyboard (source only), a synth (destination only) and a device with
// both — and checks the port list, input, output, hot-plugging and PolyPI's own virtual port.
#include "midi/MidiBackend.h"

#include <CoreMIDI/CoreMIDI.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace polypi::midi;

namespace
{
int failures = 0;
#define CHECK(c)                                                                                                \
    do                                                                                                          \
    {                                                                                                           \
        if (!(c))                                                                                               \
        {                                                                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                            \
            ++failures;                                                                                         \
        }                                                                                                       \
        else                                                                                                    \
            std::printf("ok   %s\n", #c);                                                                       \
    } while (0)

struct Received
{
    uint32_t handle;
    std::vector<uint8_t> bytes;
};

struct TestListener final : Backend::Listener
{
    std::atomic<int> changes{ 0 };
    std::mutex m;
    std::vector<Received> got;
    void portsChanged() override { ++changes; }
    void received(uint32_t handle, const uint8_t* msg, size_t len) override
    {
        std::lock_guard<std::mutex> lock(m);
        got.push_back({ handle, std::vector<uint8_t>(msg, msg + len) });
    }
    bool has(uint32_t handle, std::vector<uint8_t> bytes)
    {
        std::lock_guard<std::mutex> lock(m);
        for (const Received& r : got)
            if (r.handle == handle && r.bytes == bytes)
                return true;
        return false;
    }
};

template <typename F> bool waitFor(F cond, int ms = 2000)
{
    for (int i = 0; i < ms / 10; ++i)
    {
        if (cond())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return cond();
}

// MIDI 1.0 bytes -> one UMP word (as the backend sends them).
void sendFrom(MIDIEndpointRef source, std::vector<uint8_t> b)
{
    const uint32_t type = b[0] >= 0xF0 ? 1u : 2u;
    const uint32_t w = (type << 28) | (uint32_t(b[0]) << 16) | (b.size() > 1 ? uint32_t(b[1]) << 8 : 0) |
                       (b.size() > 2 ? uint32_t(b[2]) : 0);
    MIDIEventList list;
    MIDIEventPacket* p = MIDIEventListInit(&list, kMIDIProtocol_1_0);
    MIDIEventListAdd(&list, sizeof(list), p, 0, 1, &w);
    MIDIReceivedEventList(source, &list);
}

// What a test destination (a made-up synth) received, as the first word of each UMP.
struct Sink
{
    std::mutex m;
    std::vector<uint32_t> words;
    void add(const MIDIEventList* list)
    {
        std::lock_guard<std::mutex> lock(m);
        const MIDIEventPacket* p = &list->packet[0];
        for (UInt32 i = 0; i < list->numPackets; ++i, p = MIDIEventPacketNext(p))
            for (UInt32 k = 0; k < p->wordCount; ++k)
                words.push_back(p->words[k]);
    }
    bool has(uint32_t w)
    {
        std::lock_guard<std::mutex> lock(m);
        for (uint32_t x : words)
            if (x == w)
                return true;
        return false;
    }
};

const PortInfo* find(const std::vector<PortInfo>& ports, const std::string& name)
{
    for (const PortInfo& p : ports)
        if (p.name == name)
            return &p;
    return nullptr;
}
} // namespace

int main()
{
    auto backend = createCoreMidiBackend(true);
    CHECK(backend != nullptr && coreMidiAvailable());
    TestListener listener;
    CHECK(backend->start(listener));
    // The backend's client must be the process's first: CoreMIDI delivers every client's notifications on
    // the run loop that was current when the first client was created (as in polypi, where it is the only one).

    // The "devices": endpoints of a second client.
    MIDIClientRef dev = 0;
    MIDIClientCreateWithBlock(CFSTR("PolyPI test devices"), &dev, nullptr);
    MIDIEndpointRef keyboard = 0, pairSrc = 0, synth = 0, pairDst = 0;
    Sink synthSink, pairSink, programsSink;
    Sink* synthP = &synthSink; // blocks capture by value: hand them pointers
    Sink* pairP = &pairSink;
    Sink* programsP = &programsSink;
    MIDISourceCreateWithProtocol(dev, CFSTR("Test Keyboard"), kMIDIProtocol_1_0, &keyboard);
    MIDIDestinationCreateWithProtocol(dev, CFSTR("Test Synth"), kMIDIProtocol_1_0, &synth,
                                      ^(const MIDIEventList* l, void*) { synthP->add(l); });
    MIDISourceCreateWithProtocol(dev, CFSTR("Test Pair"), kMIDIProtocol_1_0, &pairSrc);
    MIDIDestinationCreateWithProtocol(dev, CFSTR("Test Pair"), kMIDIProtocol_1_0, &pairDst,
                                      ^(const MIDIEventList* l, void*) { pairP->add(l); });

    CHECK(waitFor([&] { return listener.changes.load() > 0; })); // the devices appeared: notified
    std::vector<PortInfo> ports = backend->ports();
    const PortInfo* kb = find(ports, "Test Keyboard");
    const PortInfo* sy = find(ports, "Test Synth");
    const PortInfo* pr = find(ports, "Test Pair");
    const PortInfo* own = find(ports, "PolyPI port (programs)");
    CHECK(kb != nullptr && kb->input && !kb->output);
    CHECK(sy != nullptr && !sy->input && sy->output);
    CHECK(pr != nullptr && pr->input && pr->output); // source + destination of one name = one device
    CHECK(own != nullptr && own->own);
    CHECK(kb && kb->id.rfind("Test Keyboard@cm-", 0) == 0);
    int ourVirtualListed = 0;
    for (const PortInfo& p : ports)
        ourVirtualListed += p.name == "PolyPI" ? 1 : 0;
    CHECK(ourVirtualListed == 0); // our own virtual endpoints are not listed as devices
    if (!kb || !sy || !pr || !own)
        return 1;
    const uint32_t kbH = kb->handle, syH = sy->handle, prH = pr->handle, ownH = own->handle;

    // input: listen to the keyboard, play a note
    backend->setListening(kbH, true);
    sendFrom(keyboard, { 0x90, 60, 100 });
    CHECK(waitFor([&] { return listener.has(kbH, { 0x90, 60, 100 }); }));
    sendFrom(keyboard, { 0xC2, 5 }); // program change: 2 bytes
    CHECK(waitFor([&] { return listener.has(kbH, { 0xC2, 5 }); }));
    sendFrom(keyboard, { 0xF8 }); // clock
    CHECK(waitFor([&] { return listener.has(kbH, { 0xF8 }); }));
    backend->setListening(kbH, false);
    sendFrom(keyboard, { 0x80, 60, 0 });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(!listener.has(kbH, { 0x80, 60, 0 }));

    // output: to the synth and to the paired device
    const uint8_t cc[3] = { 0xB0, 7, 100 }, clock[1] = { 0xF8 }, pc[2] = { 0xC1, 9 };
    CHECK(backend->send(syH, cc, 3));
    CHECK(waitFor([&] { return synthSink.has(0x20B00764u); }));
    CHECK(backend->send(syH, clock, 1));
    CHECK(waitFor([&] { return synthSink.has(0x10F80000u); }));
    CHECK(backend->send(prH, pc, 2));
    CHECK(waitFor([&] { return pairSink.has(0x20C10900u); }));
    CHECK(!backend->send(kbH, cc, 3)); // the keyboard has no destination

    // our own port: a program listens to "PolyPI" and sends to it
    MIDIEndpointRef polypiSource = 0, polypiDest = 0;
    for (ItemCount i = 0; i < MIDIGetNumberOfSources(); ++i)
    {
        CFStringRef n = nullptr;
        MIDIObjectGetStringProperty(MIDIGetSource(i), kMIDIPropertyName, &n);
        if (n && CFStringCompare(n, CFSTR("PolyPI"), 0) == kCFCompareEqualTo)
            polypiSource = MIDIGetSource(i);
        if (n)
            CFRelease(n);
    }
    for (ItemCount i = 0; i < MIDIGetNumberOfDestinations(); ++i)
    {
        CFStringRef n = nullptr;
        MIDIObjectGetStringProperty(MIDIGetDestination(i), kMIDIPropertyName, &n);
        if (n && CFStringCompare(n, CFSTR("PolyPI"), 0) == kCFCompareEqualTo)
            polypiDest = MIDIGetDestination(i);
        if (n)
            CFRelease(n);
    }
    CHECK(polypiSource != 0 && polypiDest != 0);
    MIDIPortRef programIn = 0, programOut = 0;
    MIDIInputPortCreateWithProtocol(dev, CFSTR("program in"), kMIDIProtocol_1_0, &programIn,
                                    ^(const MIDIEventList* l, void*) { programsP->add(l); });
    MIDIOutputPortCreate(dev, CFSTR("program out"), &programOut);
    MIDIPortConnectSource(programIn, polypiSource, nullptr);
    const uint8_t note[3] = { 0x91, 64, 90 };
    CHECK(backend->send(ownH, note, 3));
    CHECK(waitFor([&] { return programsSink.has(0x20914000u | 90u); }));
    {
        const uint32_t w = 0x20923C40u; // note on ch 3, from a program to "PolyPI"
        MIDIEventList list;
        MIDIEventPacket* p = MIDIEventListInit(&list, kMIDIProtocol_1_0);
        MIDIEventListAdd(&list, sizeof(list), p, 0, 1, &w);
        MIDISendEventList(programOut, polypiDest, &list);
    }
    CHECK(waitFor([&] { return listener.has(0, { 0x92, 0x3C, 0x40 }); })); // handle 0: a program

    // hot plug: the keyboard goes away and comes back
    const int before = listener.changes.load();
    MIDIEndpointDispose(keyboard);
    CHECK(waitFor([&] { return listener.changes.load() > before; }));
    CHECK(find(backend->ports(), "Test Keyboard") == nullptr);
    const int before2 = listener.changes.load();
    MIDISourceCreateWithProtocol(dev, CFSTR("Test Keyboard"), kMIDIProtocol_1_0, &keyboard);
    CHECK(waitFor([&] { return listener.changes.load() > before2; }));
    CHECK(find(backend->ports(), "Test Keyboard") != nullptr);

    backend->stop();
    MIDIClientDispose(dev);
    std::printf("%s (%d failure(s))\n", failures == 0 ? "PASS" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
