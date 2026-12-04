// A MIDI backend with made-up devices: for the tests (two "USB" devices plugged in and out at
// will, what the router sent to each of them, input injected as if played) and for the menu on a
// machine without ALSA ([midi] backend = virtual, virtual_devices = "KeyStep 32, Microfreak").
#pragma once

#include "midi/MidiBackend.h"

#include <mutex>
#include <string>
#include <vector>

namespace polypi
{
namespace midi
{

class VirtualMidiBackend final : public Backend
{
  public:
    struct Sent
    {
        int64_t ns = 0; // when the router handed it over (MidiTime nowNs)
        std::vector<uint8_t> bytes;
    };

    const char* name() const override { return "virtual"; }
    std::string description() const override;
    bool start(Listener& l) override;
    void stop() override;
    std::vector<PortInfo> ports() override;
    void setListening(uint32_t handle, bool on) override;
    bool send(uint32_t handle, const uint8_t* msg, size_t len) override;

    // ---- the "hardware" side (any thread)
    // Plugs a device in (id stays the same across replugs; the handle changes, as ALSA client
    // numbers do). False if it is plugged in already.
    bool plug(const std::string& id, const std::string& name, bool input = true, bool output = true);
    bool unplug(const std::string& id);
    // A message played on the device: delivered only while the router listens to it.
    bool play(const std::string& id, const std::vector<uint8_t>& msg);
    bool listening(const std::string& id);
    // What was sent to a device since the last call (kept across replugs).
    std::vector<Sent> takeSent(const std::string& id);

  private:
    struct Device
    {
        std::string id, name;
        uint32_t handle = 0; // 0: unplugged
        bool input = true, output = true;
        bool listening = false;
        std::vector<Sent> sent;
    };
    Device* find(const std::string& id);
    Device* find(uint32_t handle);

    std::mutex mutex;
    std::vector<Device> devices;
    Listener* listener = nullptr;
    uint32_t nextHandle = 1;
};

} // namespace midi
} // namespace polypi
