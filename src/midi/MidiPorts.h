// The firmware's two MIDI ports on the Pi: UsbMidi and UartMidi of Platform.h, both backed by the
// MIDI router (MidiRouter.h). Encoding follows the device: channels 1..16 in the API, pitch bend
// -8192..8191; reading pops one message and calls the firmware's receive actions like
// platforms/imx/source/UsbMidiImpl.cpp / UartMidiImpl.cpp (the Arduino MIDI library on the jack).
#pragma once

#include "midi/MidiRouter.h"
#include "Platform.h"

namespace polypi
{
namespace midi
{

// What both ports share: encoding into the router.
template <class Base>
class RoutedPort : public Base
{
  public:
    RoutedPort(Router& router, TrackerPort port) : router(router), port(port) {}

    bool isReadAvailable() override { return router.readAvailable(port); }
    void sendRealTime(Midi::MessageType type) override
    {
        switch (type)
        {
        case Midi::kClock:
        case Midi::kStart:
        case Midi::kContinue:
        case Midi::kStop:
        case Midi::kActiveSensing:
        case Midi::kSystemReset: send1(static_cast<uint8_t>(type)); break;
        default: break;
        }
    }
    void sendControlChange(uint8_t index, uint8_t value, uint8_t channel) override { send3(0xB0, channel, index, value); }
    void sendProgramChange(uint8_t program, uint8_t channel) override { send2(0xC0, channel, program); }
    void sendAfterTouch(uint8_t value, uint8_t channel) override { send2(0xD0, channel, value); }
    void sendPolyPressure(uint8_t note, uint8_t value, uint8_t channel) override { send3(0xA0, channel, note, value); }
    void sendPitchBend(int value, uint8_t channel) override
    {
        value = value < -8192 ? -8192 : (value > 8191 ? 8191 : value);
        value += 8192;
        send3(0xE0, channel, static_cast<uint8_t>(value & 0x7F), static_cast<uint8_t>((value >> 7) & 0x7F));
    }
    void sendNoteOn(uint8_t note, uint8_t velocity, uint8_t channel) override { send3(0x90, channel, note, velocity); }
    void sendNoteOff(uint8_t note, uint8_t velocity, uint8_t channel) override { send3(0x80, channel, note, velocity); }

  protected:
    static uint8_t status(uint8_t type, uint8_t channel)
    {
        // 1..16 on the API (0 is taken as channel 1, out-of-range values wrap like 4 bits on the wire)
        return static_cast<uint8_t>(type | ((channel == 0 ? 0 : channel - 1) & 0x0F));
    }
    void send1(uint8_t b)
    {
        router.send(port, &b, 1);
    }
    void send2(uint8_t type, uint8_t channel, uint8_t d1)
    {
        const uint8_t m[2] = { status(type, channel), static_cast<uint8_t>(d1 & 0x7F) };
        router.send(port, m, 2);
    }
    void send3(uint8_t type, uint8_t channel, uint8_t d1, uint8_t d2)
    {
        const uint8_t m[3] = { status(type, channel), static_cast<uint8_t>(d1 & 0x7F), static_cast<uint8_t>(d2 & 0x7F) };
        router.send(port, m, 3);
    }

    Router& router;
    const TrackerPort port;
};

class RoutedUsbMidi final : public RoutedPort<UsbMidi>
{
  public:
    explicit RoutedUsbMidi(Router& r) : RoutedPort(r, kUsbPort) {}
    void read() override;
    void setReceiveActions(MidiReceiveActions* actions) override;

  private:
    MidiReceiveActions receive{};
};

class RoutedUartMidi final : public RoutedPort<UartMidi>
{
  public:
    explicit RoutedUartMidi(Router& r) : RoutedPort(r, kDinPort) {}
    void init() override {}
    void read() override;
    void setReceiveActions(MidiReceiveActions* actions) override;
    void setReceiveNoteOnAction(void (*action)(uint8_t, uint8_t, uint8_t)) override { receive.noteOn = action; }

  private:
    MidiReceiveActions receive{};
};

} // namespace midi
} // namespace polypi
