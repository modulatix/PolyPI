// MIDI transport of the port: what the router needs from the system's MIDI - a list of ports
// (USB MIDI devices, other programs), hot-plug notifications, input and output of complete messages.
//
// Implementations: ALSA sequencer (MidiAlsa, Linux), CoreMIDI (MidiCoreMidi, macOS), VirtualMidiBackend
// (MidiVirtual: devices made up by tests or by [midi] virtual_devices). No SDL, no firmware.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace polypi
{
class PortConfig;

namespace midi
{

struct PortInfo
{
    uint32_t handle = 0; // the backend's handle for this session (a reconnected device may get another)
    std::string id;      // stable across reconnects: name + where it is plugged ("KeyStep 32:KeyStep 32 MIDI 1@usb-1-1.2")
    std::string name;    // for people ("KeyStep 32")
    bool input = false;  // it sends MIDI to us
    bool output = false; // it takes MIDI from us
    bool own = false;    // our own port that other programs connect to (gets what no listed device sent)
};

class Backend
{
  public:
    class Listener
    {
      public:
        // The port list changed (device plugged in or out). Any thread; call ports() later.
        virtual void portsChanged() = 0;
        // A complete message (status byte first, no SysEx) and its sender's handle: a port we listen
        // to, or anything else connected to our own port. Backend thread.
        virtual void received(uint32_t handle, const uint8_t* msg, size_t len) = 0;

      protected:
        ~Listener() = default;
    };

    virtual ~Backend() = default;
    virtual const char* name() const = 0;
    // A line for the menu: client number, virtual port...
    virtual std::string description() const { return name(); }
    virtual bool start(Listener& listener) = 0;
    virtual void stop() = 0;
    virtual std::vector<PortInfo> ports() = 0;
    // Receive from a port (subscribe) or stop.
    virtual void setListening(uint32_t handle, bool on) = 0;
    // One complete message to a port. Called from the router's output thread only.
    virtual bool send(uint32_t handle, const uint8_t* msg, size_t len) = 0;
};

// ALSA sequencer backend: a client "PolyPI" with one port that other programs may connect to
// (virtualPort; then it is listed as a device too). Null where ALSA is not built in (macOS).
std::unique_ptr<Backend> createAlsaBackend(bool virtualPort);
bool alsaAvailable();

// CoreMIDI backend: a client "PolyPI"; with virtualPort also a virtual source and destination "PolyPI" for
// other programs (listed as a device too). Null where CoreMIDI is not built in (Linux).
std::unique_ptr<Backend> createCoreMidiBackend(bool virtualPort);
bool coreMidiAvailable();

} // namespace midi
} // namespace polypi
