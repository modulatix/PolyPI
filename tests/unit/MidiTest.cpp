// MIDI devices and routing (MidiRouter) with virtual devices (VirtualMidiBackend), alone and
// with the firmware.
//
//   polypi_midi_test --unit                 the router alone (ctest): routing, clock, input, hot plug,
//                                           settings saved to polypi.ini and restored by id / by name
//   polypi_midi_test <card dir> <out dir>   the same, then with the firmware and the real audio pipeline
//                                           (AudioRenderer + WavDevice at the card's pace), two devices:
//     "Keys"  (device 1): In USB, Out USB, channel 1 -> Keys, clock master
//     "Synth" (device 2): In off, Out USB, channel 2 -> Synth, Clock out on
//   1. notes played on Keys play the tracker's instrument (sound in the output), through the USB and the
//      DIN port; Synth's input is not listened to;
//   2. a pattern with MIDI tracks 9 and 10 (instruments 49/50 = channels 1/2): Keys gets only channel 1,
//      Synth only channel 2; Synth gets Start, clock at 24 PPQN with the project's tempo, Stop; Keys no clock;
//   3. Synth unplugged and plugged back while playing: nothing breaks, Keys keeps playing, Synth comes back
//      with its routes (new handle, same settings); a third device plugged in meanwhile gets defaults;
//   4. Start/clock/Stop from the clock master (Keys) drive the sequencer; the same from Synth do not.
#include "audio/AudioFiles.h"
#include "audio/AudioRenderer.h"
#include "platform/HardwareGlue.h"
#include "platform/Log.h"
#include "midi/MidiRouter.h"
#include "midi/MidiTime.h"
#include "midi/MidiVirtual.h"
#include "platform/PlatformImpl.h"
#include "config/PortConfig.h"
#include "Tracker.h"
#include "fileManager.h"
#include "mtMidi.h"
#include "mtSequencer.h"
#include "mtStructs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace
{
const char* kTag = "miditest";
int failures = 0;

#define EXPECT(cond)                                                                               \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++failures;                                                                            \
            PLOG_E(kTag, "FAIL %s:%d: %s", __FILE__, __LINE__, #cond);                             \
        }                                                                                          \
        else                                                                                       \
            PLOG_I(kTag, "ok: %s", #cond);                                                         \
    } while (0)

using namespace polypi::midi;
using Bytes = std::vector<uint8_t>;
using Sent = VirtualMidiBackend::Sent;

struct Counts
{
    int notesOn[16] = {};
    int notesOff[16] = {};
    int clocks = 0, starts = 0, stops = 0, continues = 0, other = 0;
    std::vector<int64_t> clockNs;
    int notesOnTotal() const
    {
        int n = 0;
        for (int v : notesOn)
            n += v;
        return n;
    }
};

Counts count(const std::vector<Sent>& sent)
{
    Counts c;
    for (const Sent& s : sent)
    {
        if (s.bytes.empty())
            continue;
        const uint8_t st = s.bytes[0];
        if (st == 0xF8)
        {
            ++c.clocks;
            c.clockNs.push_back(s.ns);
        }
        else if (st == 0xFA)
            ++c.starts;
        else if (st == 0xFC)
            ++c.stops;
        else if (st == 0xFB)
            ++c.continues;
        else if ((st & 0xF0) == 0x90 && s.bytes.size() == 3 && s.bytes[2] > 0)
            ++c.notesOn[st & 0x0F];
        else if ((st & 0xF0) == 0x80 || (st & 0xF0) == 0x90)
            ++c.notesOff[st & 0x0F];
        else
            ++c.other;
    }
    return c;
}

std::string tempDir(const char* name)
{
    char tmpl[256];
    std::snprintf(tmpl, sizeof(tmpl), "%s/polypi-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", name);
    const char* d = ::mkdtemp(tmpl);
    return d ? d : "/tmp";
}

bool writeFile(const std::string& path, const std::string& text)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr)
        return false;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return true;
}

std::string readFile(const std::string& path)
{
    std::string s;
    if (FILE* f = std::fopen(path.c_str(), "rb"))
    {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
            s.append(buf, n);
        std::fclose(f);
    }
    return s;
}

const DeviceInfo* findDevice(const std::vector<DeviceInfo>& list, const std::string& id)
{
    for (const DeviceInfo& d : list)
        if (d.id == id)
            return &d;
    return nullptr;
}

void sendNote(Router& r, TrackerPort port, int channel, int note)
{
    const uint8_t on[3] = { static_cast<uint8_t>(0x90 | (channel - 1)), static_cast<uint8_t>(note), 100 };
    const uint8_t off[3] = { static_cast<uint8_t>(0x80 | (channel - 1)), static_cast<uint8_t>(note), 0 };
    r.send(port, on, 3);
    r.send(port, off, 3);
}

// ================================================================ 0. the router alone

void unitTests()
{
    PLOG_I(kTag, "== router alone");
    const std::string dir = tempDir("midi");
    const std::string ini = dir + "/polypi.ini";
    writeFile(ini, "; MIDI test (comment must survive)\n[midi]\nbackend = virtual\n");

    // --- routing, clock, input, settings saved
    {
        polypi::PortConfig cfg;
        EXPECT(cfg.load(ini));
        Router r;
        r.load(&cfg);
        auto vb = std::make_unique<VirtualMidiBackend>();
        VirtualMidiBackend* v = vb.get();
        v->plug("A:A MIDI 1@usb-1-1", "A");
        v->plug("B:B MIDI 1@usb-1-2", "B");
        EXPECT(r.start(std::move(vb)));
        std::vector<DeviceInfo> devs = r.devices();
        EXPECT(devs.size() == 2 && devs[0].number == 1 && devs[1].number == 2 && devs[0].connected && devs[1].connected);
        EXPECT(v->listening("A:A MIDI 1@usb-1-1") && v->listening("B:B MIDI 1@usb-1-2")); // default In = USB

        // Defaults: Out = USB, every channel, no clock.
        sendNote(r, kUsbPort, 1, 60);
        sendNote(r, kDinPort, 1, 61);
        const uint8_t clock = 0xF8;
        r.send(kUsbPort, &clock, 1);
        EXPECT(r.flush());
        Counts a = count(v->takeSent("A:A MIDI 1@usb-1-1"));
        EXPECT(a.notesOn[0] == 1 && a.notesOff[0] == 1 && a.clocks == 0); // DIN not routed by default
        EXPECT(count(v->takeSent("B:B MIDI 1@usb-1-2")).notesOn[0] == 1);

        // A: Out USB+DIN, clock on; B: Out DIN only; ch1 -> A, ch2 -> B.
        r.setOut("A:A MIDI 1@usb-1-1", portBit(kUsbPort) | portBit(kDinPort));
        r.setClock("A:A MIDI 1@usb-1-1", true);
        r.setOut("B:B MIDI 1@usb-1-2", portBit(kDinPort));
        r.setChannelDevices(1, { "A:A MIDI 1@usb-1-1" });
        r.setChannelDevices(2, { "B:B MIDI 1@usb-1-2" });
        sendNote(r, kUsbPort, 1, 60); // -> A
        sendNote(r, kDinPort, 2, 62); // -> B
        sendNote(r, kUsbPort, 2, 63); // B does not take USB: nobody
        sendNote(r, kDinPort, 3, 64); // ch3: all devices on DIN: A and B
        // The firmware's clock on both ports (Config > MIDI > Clock out: USB + DIN) is one pulse.
        r.send(kUsbPort, &clock, 1);
        r.send(kDinPort, &clock, 1);
        EXPECT(r.flush());
        a = count(v->takeSent("A:A MIDI 1@usb-1-1"));
        Counts b = count(v->takeSent("B:B MIDI 1@usb-1-2"));
        EXPECT(a.notesOn[0] == 1 && a.notesOn[1] == 0 && a.notesOn[2] == 1 && a.notesOnTotal() == 2);
        EXPECT(b.notesOn[0] == 0 && b.notesOn[1] == 1 && b.notesOn[2] == 1 && b.notesOnTotal() == 2);
        EXPECT(a.clocks == 1 && b.clocks == 0);

        // Input: A -> USB port, B -> DIN port; B's clock ignored (not master), A's taken once A is master.
        r.setIn("B:B MIDI 1@usb-1-2", InMode::kDin);
        EXPECT(v->play("A:A MIDI 1@usb-1-1", { 0x91, 60, 100 }));
        EXPECT(v->play("B:B MIDI 1@usb-1-2", { 0xB0, 7, 99 }));
        EXPECT(v->play("B:B MIDI 1@usb-1-2", { 0xF8 }));
        Message m;
        EXPECT(r.read(kUsbPort, m) && m.len == 3 && m.bytes[0] == 0x91 && m.bytes[1] == 60);
        EXPECT(!r.readAvailable(kUsbPort));
        EXPECT(r.read(kDinPort, m) && m.bytes[0] == 0xB0 && m.bytes[2] == 99);
        EXPECT(!r.readAvailable(kDinPort)); // B's clock dropped
        r.setClockMaster("A:A MIDI 1@usb-1-1");
        EXPECT(v->play("A:A MIDI 1@usb-1-1", { 0xFA }));
        EXPECT(v->play("B:B MIDI 1@usb-1-2", { 0xFA }));
        EXPECT(r.read(kUsbPort, m) && m.len == 1 && m.bytes[0] == 0xFA);
        EXPECT(!r.readAvailable(kUsbPort) && !r.readAvailable(kDinPort));
        // In off: not listened to at all (unless clock master).
        r.setIn("B:B MIDI 1@usb-1-2", InMode::kOff);
        EXPECT(!v->listening("B:B MIDI 1@usb-1-2"));
        r.setIn("A:A MIDI 1@usb-1-1", InMode::kOff);
        EXPECT(v->listening("A:A MIDI 1@usb-1-1")); // master
        EXPECT(v->play("A:A MIDI 1@usb-1-1", { 0x90, 60, 100 }) && !r.readAvailable(kUsbPort));
        r.setIn("A:A MIDI 1@usb-1-1", InMode::kUsb);

        // Panic: note-offs for what sounds, All Notes Off on 16 channels.
        const uint8_t held[3] = { 0x90, 70, 100 };
        r.send(kUsbPort, held, 3);
        EXPECT(r.flush());
        v->takeSent("A:A MIDI 1@usb-1-1");
        r.panic();
        EXPECT(r.flush());
        const std::vector<Sent> p = v->takeSent("A:A MIDI 1@usb-1-1");
        int noteOff70 = 0, allNotesOff = 0;
        for (const Sent& s : p)
        {
            noteOff70 += s.bytes.size() == 3 && s.bytes[0] == 0x80 && s.bytes[1] == 70;
            allNotesOff += s.bytes.size() == 3 && (s.bytes[0] & 0xF0) == 0xB0 && s.bytes[1] == 123;
        }
        EXPECT(noteOff70 == 1 && allNotesOff == 16);
        v->takeSent("B:B MIDI 1@usb-1-2");

        // Hot plug: B away -> nothing for it, no crash; back with a new handle -> same settings.
        EXPECT(v->unplug("B:B MIDI 1@usb-1-2"));
        r.rescanNow();
        devs = r.devices();
        EXPECT(findDevice(devs, "B:B MIDI 1@usb-1-2") && !findDevice(devs, "B:B MIDI 1@usb-1-2")->connected);
        sendNote(r, kDinPort, 2, 62);
        EXPECT(r.flush());
        EXPECT(v->takeSent("B:B MIDI 1@usb-1-2").empty());
        EXPECT(v->plug("B:B MIDI 1@usb-1-2", "B"));
        r.rescanNow();
        sendNote(r, kDinPort, 2, 62);
        EXPECT(r.flush());
        b = count(v->takeSent("B:B MIDI 1@usb-1-2"));
        EXPECT(b.notesOn[1] == 1);
        r.update(); // main thread: write [midi]
        r.stop();
    }
    const std::string saved = readFile(ini);
    PLOG_I(kTag, "saved polypi.ini:\n%s", saved.c_str());
    EXPECT(saved.find("; MIDI test (comment must survive)") != std::string::npos);
    EXPECT(saved.find("device1 = A:A MIDI 1@usb-1-1") != std::string::npos);
    EXPECT(saved.find("device1.out = usb din") != std::string::npos);
    EXPECT(saved.find("device1.clock = on") != std::string::npos);
    EXPECT(saved.find("device2.out = din") != std::string::npos);
    EXPECT(saved.find("device2.in = off") != std::string::npos);
    EXPECT(saved.find("ch1 = 1") != std::string::npos && saved.find("ch2 = 2") != std::string::npos);
    EXPECT(saved.find("clock_master = 1") != std::string::npos);

    // --- a new start: settings from polypi.ini; A comes back in another USB socket (matched by name),
    // B is still away (kept, shown as not connected), a new device C gets the next number and defaults.
    {
        polypi::PortConfig cfg;
        EXPECT(cfg.load(ini));
        Router r;
        r.load(&cfg);
        auto vb = std::make_unique<VirtualMidiBackend>();
        VirtualMidiBackend* v = vb.get();
        v->plug("A:A MIDI 1@usb-1-3", "A");
        v->plug("C:C MIDI 1@usb-1-4", "C");
        EXPECT(r.start(std::move(vb)));
        const std::vector<DeviceInfo> devs = r.devices();
        const DeviceInfo* a = findDevice(devs, "A:A MIDI 1@usb-1-3");
        const DeviceInfo* b = findDevice(devs, "B:B MIDI 1@usb-1-2");
        const DeviceInfo* c = findDevice(devs, "C:C MIDI 1@usb-1-4");
        EXPECT(a && a->number == 1 && a->connected && a->settings.clock && a->settings.out == 3 && a->clockMaster);
        EXPECT(b && b->number == 2 && !b->connected && b->settings.in == InMode::kOff);
        EXPECT(c && c->number == 3 && c->connected && c->settings.out == portBit(kUsbPort) && !c->settings.clock);
        EXPECT(r.channelDevices(1) == std::vector<std::string>{ "A:A MIDI 1@usb-1-3" });
        sendNote(r, kUsbPort, 1, 60);
        sendNote(r, kUsbPort, 2, 61); // only B (away)
        EXPECT(r.flush());
        const Counts ca = count(v->takeSent("A:A MIDI 1@usb-1-3"));
        const Counts cc = count(v->takeSent("C:C MIDI 1@usb-1-4"));
        EXPECT(ca.notesOn[0] == 1 && ca.notesOnTotal() == 1);
        EXPECT(cc.notesOnTotal() == 0); // ch1 -> A, ch2 -> B only
        EXPECT(r.forget("B:B MIDI 1@usb-1-2"));
        EXPECT(!r.forget("A:A MIDI 1@usb-1-3")); // connected: kept
        r.update();
        r.stop();
    }
    const std::string after = readFile(ini);
    EXPECT(after.find("device1 = A:A MIDI 1@usb-1-3") != std::string::npos);
    EXPECT(after.find("device2") == std::string::npos);
    EXPECT(after.find("device3 = C:C MIDI 1@usb-1-4") != std::string::npos);
    EXPECT(after.find("ch2 =") == std::string::npos); // B was forgotten
}

// ================================================================ 1-4. with the firmware

PlatformImpl* gPlatform = nullptr;
Tracker* gTracker = nullptr;

void step()
{
    gPlatform->update();
    gTracker->update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void runFor(double seconds)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < end)
        step();
}

uint8_t waitFileManager(const char* what, double timeoutSeconds = 60)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    uint8_t last = newFileManager.getStatus();
    auto idleSince = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() < end)
    {
        if (last == fmIdle && std::chrono::steady_clock::now() - idleSince > std::chrono::milliseconds(500))
            return fmIdle;
        step();
        const uint8_t s = newFileManager.getStatus();
        if (s >= fmLoadEnd)
        {
            PLOG_I(kTag, "%s: status %d", what, s);
            newFileManager.clearStatus();
            runFor(0.2);
            return s;
        }
        if (s == fmIdle && last != fmIdle)
        {
            runFor(0.2);
            return fmIdle;
        }
        last = s;
    }
    PLOG_E(kTag, "%s: timeout (status %d)", what, newFileManager.getStatus());
    return fmError;
}

// RMS of the last `seconds` the card played.
double outputRms(polypi::WavDevice& device, const std::string& wavPath, uint64_t fromFrame, uint64_t toFrame)
{
    device.flush();
    std::vector<int16_t> w;
    if (!polypi::readWav(wavPath, w))
        return -1;
    toFrame = std::min<uint64_t>(toFrame, w.size() / 2);
    double sum = 0;
    for (uint64_t i = fromFrame; i < toFrame; ++i)
        sum += double(w[2 * i]) * w[2 * i] + double(w[2 * i + 1]) * w[2 * i + 1];
    return toFrame > fromFrame ? std::sqrt(sum / (2.0 * (toFrame - fromFrame))) : 0;
}

int firmwareTests(const std::string& card, const std::string& out)
{
    PLOG_I(kTag, "== with the firmware (card %s)", card.c_str());
    // A 1 s sine for instrument 1.
    {
        ::mkdir((card + "/Samples").c_str(), 0777);
        std::vector<int16_t> s(44100 * 2);
        for (size_t i = 0; i < s.size() / 2; ++i)
            s[2 * i] = s[2 * i + 1] = int16_t(12000 * std::sin(i * 2 * M_PI * 220 / 44100));
        polypi::WavWriter w;
        EXPECT(w.open(card + "/Samples/T9 Sine.wav", 2));
        w.write(s.data(), int(s.size() / 2));
        w.close();
    }
    const std::string ini = out + "/polypi.ini";
    writeFile(ini, "[midi]\nbackend = virtual\n");
    static polypi::PortConfig cfg;
    EXPECT(cfg.load(ini));

    PlatformImpl::Options options;
    options.display = PlatformImpl::DisplayKind::kNull;
    options.sdRoot = card;
    options.configBinPath = out + "/config.bin";
    static PlatformImpl platform(options);
    gPlatform = &platform;
    polypi::setGluePlatform(&platform);
    Router& router = platform.midi();

    const std::string keys = "test:Keys@usb-1-1", synth = "test:Synth@usb-1-2", third = "test:Third@usb-1-3";
    auto vb = std::make_unique<VirtualMidiBackend>();
    VirtualMidiBackend* v = vb.get();
    v->plug(keys, "Keys");
    v->plug(synth, "Synth");
    router.load(&cfg);
    EXPECT(router.start(std::move(vb)));
    router.setIn(synth, InMode::kOff);
    router.setClock(synth, true);
    router.setChannelDevices(1, { keys });
    router.setChannelDevices(2, { synth });
    router.setClockMaster(keys);

    Tracker* tracker = Tracker::getInstance();
    gTracker = tracker;
    if (auto startDisplay = tracker->getStartDisplayFunc())
        startDisplay(&platform);
    platform.init();
    tracker->init(&platform);

    static polypi::AudioRenderer renderer;
    polypi::AudioRenderer::Options ro;
    renderer.start(tracker, &platform, ro);
    static polypi::WavDevice device;
    const std::string wav = out + "/output.wav";
    EXPECT(device.start(renderer, wav, ro.bufferFrames));
    runFor(3.0);

    // The firmware's MIDI config (Config > MIDI): notes in from USB and DIN on any channel, notes /
    // clock / transport out on USB, no transposition, internal clock.
    mtConfig.midi.notesInMode = notesIn_usb_and_jack;
    mtConfig.midi.notesInChannel = 0;
    mtConfig.midi.notesOutMode = notesOut_mode_usb;
    mtConfig.midi.clkOut = clockOut_usb;
    mtConfig.midi.transportOut = clockOut_usb;
    mtConfig.midi.clkIn = clockIn_Internal;
    mtConfig.midi.transportIn = clockIn_Internal;
    mtConfig.midi.middleC = 2;

    {
        char dir[] = "/Samples";
        char name[] = "t9 sine";
        EXPECT(newFileManager.importSampleToProject(dir, name, 0));
        const uint8_t s = waitFileManager("import");
        EXPECT(s == fmImportSamplesEnd || s == fmIdle);
        EXPECT(mtProject.instrument[0].isActive);
    }
    mtProject.values.lastUsedInstrument = 0;
    runFor(0.5);

    // ---- 1. notes from Keys play the instrument
    {
        uint64_t a = device.frames();
        runFor(0.5);
        uint64_t b = device.frames();
        const double silence = outputRms(device, wav, a, b);
        EXPECT(v->play(keys, { 0x90, 60, 110 }));
        runFor(0.05);
        a = device.frames();
        runFor(0.5);
        b = device.frames();
        const double playing = outputRms(device, wav, a, b);
        EXPECT(v->play(keys, { 0x80, 60, 0 }));
        runFor(0.5);
        PLOG_I(kTag, "note from Keys (USB port): rms %.0f before, %.0f while held", silence, playing);
        EXPECT(silence < 50);
        EXPECT(playing > 1000);

        // The same through the DIN port (In: DIN), and Synth (In off) is not listened to.
        router.setIn(keys, InMode::kDin);
        EXPECT(!v->play(synth, { 0x90, 60, 110 }));
        a = device.frames();
        runFor(0.4);
        b = device.frames();
        const double quiet = outputRms(device, wav, a, b);
        EXPECT(v->play(keys, { 0x90, 67, 110 }));
        runFor(0.05);
        a = device.frames();
        runFor(0.5);
        b = device.frames();
        const double din = outputRms(device, wav, a, b);
        EXPECT(v->play(keys, { 0x90, 67, 0 })); // note-on with velocity 0 = off
        runFor(0.5);
        PLOG_I(kTag, "note from Keys (DIN port): rms %.0f before, %.0f while held", quiet, din);
        EXPECT(quiet < 50);
        EXPECT(din > 1000);
        router.setIn(keys, InMode::kUsb);
    }

    // ---- 2. MIDI tracks 9 and 10 -> channels 1 and 2 -> Keys and Synth; clock to Synth
    const float tempo = 120.0f;
    Sequencer::strPattern* pattern = sequencer.getActualPattern();
    for (int t = 0; t < kAllTracks; ++t)
    {
        pattern->track[t].length = 15;
        for (int s = 0; s < 16; ++s)
            pattern->track[t].step[s].note = Sequencer::STEP_NOTE_EMPTY;
    }
    for (int s = 0; s < 16; s += 4)
    {
        pattern->track[kMidiTrackFirstIdx].step[s].note = 60;
        pattern->track[kMidiTrackFirstIdx].step[s].instrument = kSampleInstrumentsCount + 0; // channel 1
        pattern->track[kMidiTrackFirstIdx + 1].step[s + 2].note = 64;
        pattern->track[kMidiTrackFirstIdx + 1].step[s + 2].instrument = kSampleInstrumentsCount + 1; // channel 2
    }
    mtProject.values.globalTempo = tempo;
    newFileManager.setActualPatternStructChanged();
    router.flush();
    v->takeSent(keys);
    v->takeSent(synth);

    const double playSeconds = 8.0;
    router.timing();
    const polypi::AudioStats playStart = renderer.snapshot();
    sequencer.playPattern();
    runFor(playSeconds);
    const polypi::AudioStats playEnd = renderer.snapshot();
    const Router::Timing tm = router.timing();
    PLOG_I(kTag, "router: %llu sent, max late %.2f ms, %llu later than 1 ms", static_cast<unsigned long long>(tm.sent),
           tm.maxLateNs / 1e6, static_cast<unsigned long long>(tm.lateOver1ms));
    sequencer.stop();
    runFor(0.5);
    router.flush();
    const Counts k = count(v->takeSent(keys));
    const Counts sy = count(v->takeSent(synth));
    PLOG_I(kTag, "Keys: notes on ch1 %d, ch2 %d, total %d, clocks %d", k.notesOn[0], k.notesOn[1], k.notesOnTotal(), k.clocks);
    PLOG_I(kTag, "Synth: notes on ch1 %d, ch2 %d, total %d, clocks %d, start %d, stop %d", sy.notesOn[0], sy.notesOn[1],
           sy.notesOnTotal(), sy.clocks, sy.starts, sy.stops);
    // 120 BPM, 16th steps: 8 steps/s, a note every 4 steps per track = 2 notes/s.
    const int expected = int(playSeconds * 2);
    EXPECT(k.notesOn[0] >= expected - 2 && k.notesOn[0] <= expected + 2 && k.notesOnTotal() == k.notesOn[0]);
    EXPECT(sy.notesOn[1] >= expected - 2 && sy.notesOn[1] <= expected + 2 && sy.notesOnTotal() == sy.notesOn[1]);
    EXPECT(k.clocks == 0 && k.starts == 0);
    EXPECT(sy.starts == 1 && sy.stops == 1);
    // Clock: 24 per quarter note. The clock follows the sound (MidiTime.h), so the tempo is measured in
    // audio time - the blocks the firmware rendered while playing; the timing of single pulses by their
    // intervals. (The WAV "card" of this test skips time when its own thread wakes up late on a busy host,
    // and the clock skips with it, as it should: those are reported, not failed.)
    {
        const std::vector<int64_t>& t = sy.clockNs;
        const double expectedMs = 60000.0 / tempo / 24.0;
        const double audioSeconds = double(playEnd.blocks - playStart.blocks) * polypi::AudioRenderer::kBlockFrames /
                                    polypi::AudioRenderer::kSampleRate;
        const double expectedClocks = audioSeconds * tempo / 60.0 * 24.0;
        PLOG_I(kTag, "clock: %d pulses in %.3f s of audio (expected %.1f at %.0f BPM)", sy.clocks, audioSeconds,
               expectedClocks, tempo);
        EXPECT(std::fabs(sy.clocks - expectedClocks) <= 3.0);
        EXPECT(t.size() > 100);
        if (t.size() > 100)
        {
            std::vector<double> iv, dev;
            for (size_t i = 25; i < t.size(); ++i) // from the second beat
            {
                iv.push_back((t[i] - t[i - 1]) / 1e6);
                dev.push_back(std::fabs(iv.back() - expectedMs));
            }
            if (FILE* f = std::fopen((out + "/clock-intervals.txt").c_str(), "w"))
            {
                for (size_t i = 1; i < t.size(); ++i)
                    std::fprintf(f, "%zu %.3f %.3f\n", i, (t[i] - t[0]) / 1e6, (t[i] - t[i - 1]) / 1e6);
                std::fclose(f);
            }
            std::sort(iv.begin(), iv.end());
            std::sort(dev.begin(), dev.end());
            const double median = iv[iv.size() / 2];
            const double p95 = dev[dev.size() * 95 / 100];
            const size_t skips = size_t(std::count_if(dev.begin(), dev.end(), [](double d) { return d > 5.0; }));
            PLOG_I(kTag, "clock intervals: median %.3f ms (ideal %.3f -> %.2f BPM), |interval - ideal| p95 %.2f ms, "
                   "max %.2f ms, %zu over 5 ms (time skipped by the WAV card's thread)",
                   median, expectedMs, 60000.0 / 24.0 / median, p95, dev.back(), skips);
            EXPECT(std::fabs(median - expectedMs) / expectedMs < 0.003);
            EXPECT(p95 < 1.5);
            EXPECT(skips <= 4);
        }
    }

    // ---- 3. hot plug while playing
    {
        sequencer.playPattern();
        runFor(1.0);
        EXPECT(v->unplug(synth));
        EXPECT(v->plug(third, "Third"));
        runFor(2.0); // the router's thread notices, the firmware keeps playing
        router.flush();
        std::vector<DeviceInfo> devs = router.devices();
        EXPECT(findDevice(devs, synth) && !findDevice(devs, synth)->connected);
        EXPECT(findDevice(devs, third) && findDevice(devs, third)->connected && findDevice(devs, third)->number == 3);
        v->takeSent(keys);
        v->takeSent(third);
        runFor(2.0);
        router.flush();
        const Counts kDuring = count(v->takeSent(keys));
        const Counts thirdDuring = count(v->takeSent(third));
        EXPECT(kDuring.notesOn[0] >= 3);
        EXPECT(thirdDuring.notesOnTotal() == 0 && thirdDuring.clocks == 0); // ch1/ch2 taken, clock off by default
        EXPECT(v->plug(synth, "Synth"));
        runFor(0.5);
        v->takeSent(synth);
        runFor(2.0);
        router.flush();
        const Counts back = count(v->takeSent(synth));
        devs = router.devices();
        const DeviceInfo* s = findDevice(devs, synth);
        PLOG_I(kTag, "Synth back: notes on ch2 %d, clocks %d", back.notesOn[1], back.clocks);
        EXPECT(s && s->connected && s->number == 2 && s->settings.clock && s->settings.in == InMode::kOff);
        EXPECT(back.notesOn[1] >= 3 && back.notesOnTotal() == back.notesOn[1]);
        EXPECT(back.clocks >= 80);
        sequencer.stop();
        runFor(0.5);
    }

    // ---- 4. clock in: only the master (Keys) drives the sequencer
    {
        mtConfig.midi.clkIn = clockIn_Usb;
        mtConfig.midi.transportIn = clockIn_Usb;
        runFor(0.3);
        router.setIn(synth, InMode::kUsb);
        EXPECT(!sequencer.isPlay());
        EXPECT(v->play(synth, { 0xFA }));
        for (int i = 0; i < 24; ++i)
        {
            v->play(synth, { 0xF8 });
            runFor(0.02);
        }
        EXPECT(!sequencer.isPlay()); // not the master
        EXPECT(v->play(keys, { 0xFA }));
        for (int i = 0; i < 48; ++i)
        {
            v->play(keys, { 0xF8 });
            runFor(0.02);
        }
        const bool playing = sequencer.isPlay();
        EXPECT(playing);
        EXPECT(v->play(keys, { 0xFC }));
        runFor(0.3);
        EXPECT(!sequencer.isPlay());
        mtConfig.midi.clkIn = clockIn_Internal;
        mtConfig.midi.transportIn = clockIn_Internal;
    }

    const polypi::AudioStats st = renderer.snapshot();
    PLOG_I(kTag, "audio: %s", renderer.statusLine().c_str());
    EXPECT(st.underruns == 0);
    device.stop();
    renderer.stop();
    platform.shutdown(); // saves [midi], all notes off
    const std::string saved = readFile(ini);
    EXPECT(saved.find("device2 = " + synth) != std::string::npos && saved.find("device2.clock = on") != std::string::npos);
    EXPECT(saved.find("device3 = " + third) != std::string::npos);
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    polypi::logSetLevel(polypi::LogLevel::kInfo);
    const bool unitOnly = argc == 2 && std::strcmp(argv[1], "--unit") == 0;
    if (!unitOnly && argc != 3)
    {
        std::fprintf(stderr, "usage: %s --unit | <card dir> <out dir>\n", argv[0]);
        return 2;
    }
    if (!unitOnly)
    {
        ::mkdir(argv[2], 0777);
        polypi::logOpenFile(std::string(argv[2]) + "/midi-test.log");
    }
    unitTests();
    if (!unitOnly)
        firmwareTests(argv[1], argv[2]);
    PLOG_I(kTag, "%s (%d failure(s))", failures == 0 ? "PASS" : "FAILED", failures);
    polypi::logClose();
    std::fflush(nullptr);
    std::_Exit(failures == 0 ? 0 : 1);
}
