// MIDI routing of the port: the firmware's two MIDI ports <-> any number of system MIDI devices.
//
// The firmware (unchanged) sees two ports, UartMidi ("DIN" jack) and UsbMidi ("USB"), and decides
// itself what goes where (Config > MIDI: notes/clock/transport out and in, per port). On the Pi both
// end up here (MidiPorts.h) and the router maps them onto devices:
//
//  Output (firmware -> devices)
//   - each device takes the channel messages of a set of tracker ports ("Out": USB, DIN, both, none);
//   - the channel table narrows that per MIDI channel: channel N -> some devices (empty: all of them).
//     MIDI tracks play instrument N on channel N, so this sends each track to its own synth;
//   - clock and transport (F8, FA, FB, FC) go to the devices with "Clock out" on, whichever tracker port
//     the firmware sent them on (the same pulse on both ports is sent once);
//   - every event leaves at its due time (MidiTime.h): aligned with the sound, the clock pulse at the
//     exact place Timer::scheduleMidiClockUs put it. A thread of the router does the sending.
//  Input (devices -> firmware)
//   - "In" of a device: off, or the tracker port its notes / CC / program changes arrive on (USB / DIN);
//   - clock, start, stop, continue and song position come only from the clock master device (one).
//  Devices
//   - listed by the backend (hot plug), known by a stable id (name + USB socket); settings stay with the
//     id while the device is away and come back when it returns (in another socket too, by name).
//   - [midi] in polypi.ini: deviceN = id, deviceN.name/.in/.out/.clock, chN, clock_master.
//
// Thread safety: send() from the audio render thread and the MIDI clock timer, read() from the render
// thread (the firmware's midiUpdate), the UI calls from the main thread, input and hot plug from the
// backend's thread. Short critical sections only; the backend is called from the router's thread.
#pragma once

#include "midi/MidiBackend.h"

#include <array>
#include <atomic>
#include <bitset>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace polypi
{
class PortConfig;

namespace midi
{

enum TrackerPort : uint8_t
{
    kUsbPort = 0, // UsbMidi
    kDinPort = 1, // UartMidi (the 3.5 mm jack on the device)
};
constexpr uint8_t portBit(TrackerPort p)
{
    return static_cast<uint8_t>(1u << p);
}

enum class InMode : uint8_t
{
    kOff,
    kUsb, // arrives as if on the tracker's USB port
    kDin, // ... on its MIDI jack
};
const char* toString(InMode m);
bool parseInMode(const std::string& s, InMode& out);

struct DeviceSettings
{
    InMode in = InMode::kUsb;
    uint8_t out = portBit(kUsbPort); // portBit() set
    bool clock = false;              // clock + transport out
};

// A device as the menu shows it.
struct DeviceInfo
{
    std::string id;
    std::string name;
    int number = 0; // deviceN in polypi.ini
    bool connected = false;
    bool canIn = false, canOut = false;
    bool own = false; // the backend's own port for other programs
    DeviceSettings settings;
    bool clockMaster = false;
    uint64_t inCount = 0, outCount = 0;
    int64_t lastInNs = 0, lastOutNs = 0; // MidiTime nowNs of the last message (0: none yet)
};

struct Message
{
    uint8_t bytes[3] = {};
    uint8_t len = 0;
};

class Router final : private Backend::Listener
{
  public:
    Router();
    ~Router();

    // [midi] devices, channel table and clock master. config may be null (in memory only); it must
    // outlive the router. Call before start().
    void load(PortConfig* config);
    // Real-time priority of the output thread (Linux SCHED_FIFO; -1 auto = 72, just above the audio
    // thread: it needs microseconds per event, and late events are clock jitter; 0 off). macOS: Mach
    // time-constraint either way unless 0. Before start().
    void setRealtimePriority(int priority) { rtPriority = priority; }
    // Takes the backend and starts it and the output thread. False (and MIDI off) without a backend or
    // if it fails to start.
    bool start(std::unique_ptr<Backend> backend);
    // All notes off on what is still sounding, then stops the backend and the thread.
    void stop();
    // Main thread, every loop iteration: writes [midi] after changes (new devices, menu).
    void update();
    bool running() const { return isRunning.load(); }
    Backend* backend() { return be.get(); }
    std::string backendDescription() const;

    // ---- firmware side
    // One complete message the firmware sent on a tracker port.
    void send(TrackerPort from, const uint8_t* msg, size_t len);
    bool readAvailable(TrackerPort port);
    bool read(TrackerPort port, Message& out);

    // ---- menu side (main thread); setters apply at once and save [midi]
    uint32_t version() const { return changes.load(); } // grows on hot plug and on every change
    std::vector<DeviceInfo> devices();
    void setIn(const std::string& id, InMode mode);
    void setOut(const std::string& id, uint8_t ports);
    void setClock(const std::string& id, bool on);
    void setClockMaster(const std::string& id); // "": none
    std::string clockMaster();
    // Devices of MIDI channel 1..16 (empty: every device on the port).
    std::vector<std::string> channelDevices(int channel);
    void setChannelDevices(int channel, const std::vector<std::string>& ids);
    // Drops the settings of a device that is not connected.
    bool forget(const std::string& id);
    // All Notes Off / All Sound Off on every channel of every output, and note-offs for what the router
    // knows is sounding.
    void panic();

    struct Activity
    {
        bool enabled = false;
        int connected = 0; // devices plugged in (without our own port)
        uint64_t in = 0, out = 0;
    };
    Activity activity() const;

    // How late the router's thread handed events to the backend (after their due time).
    struct Timing
    {
        uint64_t sent = 0;
        int64_t maxLateNs = 0;
        uint64_t lateOver1ms = 0;
    };
    Timing timing(); // the max restarts from zero after each call

    // ---- tests
    // Waits until everything queued has been handed to the backend (false on timeout).
    bool flush(int timeoutMs = 1000);
    // Applies the backend's port list now (normally the router's thread does it after portsChanged()).
    void rescanNow();

  private:
    struct Device
    {
        std::string id, name;
        int number = 0;
        uint32_t handle = 0;
        bool connected = false, canIn = false, canOut = false, own = false;
        bool listening = false;
        bool seen = false; // rescan scratch
        DeviceSettings s;
        uint16_t channelMask = 0xFFFF; // derived from the channel table
        std::array<std::bitset<128>, 16> notesOn;
        uint8_t lastRt = 0;
        uint8_t lastRtPort = 0;
        int64_t lastRtNs = 0;
        uint64_t inCount = 0, outCount = 0;
        int64_t lastInNs = 0, lastOutNs = 0;
    };
    struct OutEvent
    {
        uint32_t handle = 0;
        int64_t due = 0;
        uint8_t bytes[3] = {};
        uint8_t len = 0;
    };

    // Backend::Listener
    void portsChanged() override;
    void received(uint32_t handle, const uint8_t* msg, size_t len) override;

    void outputThread();
    void setupThread();
    void rescan();
    // with `mutex` held:
    Device* findById(const std::string& id);
    Device* findByNumber(int number);
    Device* findConnected(uint32_t handle);
    void applyListening(Device& d);
    void recomputeChannels();
    void enqueue(Device& d, const uint8_t* msg, uint8_t len, int64_t due);
    void enqueueRaw(uint32_t handle, const uint8_t* msg, uint8_t len, int64_t due);
    void saveConfig();
    void bump() { changes.fetch_add(1); }

    PortConfig* config = nullptr;
    std::unique_ptr<Backend> be;

    mutable std::mutex mutex; // devices, channel table, master
    std::vector<std::unique_ptr<Device>> devs;
    std::array<std::vector<int>, 16> channelTable; // device numbers per channel
    int master = 0;                                // device number, 0: none

    std::mutex inMutex;
    std::array<std::deque<Message>, 2> inQueue;
    static constexpr size_t kInQueueMax = 1024;

    std::mutex outMutex;
    std::condition_variable outWake;
    std::deque<OutEvent> outQueue; // sorted by due
    int inFlight = 0;
    bool rescanRequested = false;
    bool stopping = false;
    std::thread thread;

    std::atomic<bool> isRunning{ false };
    std::atomic<uint32_t> changes{ 1 };
    std::atomic<uint64_t> inTotal{ 0 }, outTotal{ 0 };
    std::atomic<int> connectedCount{ 0 };
    std::atomic<bool> saveNeeded{ false };
    uint64_t droppedIn = 0;
    Timing late; // under outMutex
    int rtPriority = -1;
};

} // namespace midi
} // namespace polypi
