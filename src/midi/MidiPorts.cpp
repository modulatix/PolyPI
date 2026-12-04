#include "midi/MidiPorts.h"

namespace polypi
{
namespace midi
{

void RoutedUsbMidi::setReceiveActions(MidiReceiveActions* actions)
{
    if (actions != nullptr)
        receive = *actions;
}

// As UsbMidiImpl::read() on i.MX: one message per call, channel 1..16.
void RoutedUsbMidi::read()
{
    Message m;
    if (!router.read(port, m))
        return;
    const uint8_t st = m.bytes[0];
    const uint8_t ch = static_cast<uint8_t>((st & 0x0F) + 1);
    switch (st >= 0xF0 ? st : st & 0xF0)
    {
    case 0xF8:
    case 0xFA:
    case 0xFB:
    case 0xFC:
        if (receive.realTime)
            receive.realTime(st);
        break;
    case 0xF2:
        if (receive.songPosition)
            receive.songPosition(static_cast<uint16_t>((m.bytes[1] & 0x7F) | ((m.bytes[2] & 0x7F) << 7)));
        break;
    case 0x80:
        if (receive.noteOff)
            receive.noteOff(ch, m.bytes[1], m.bytes[2]);
        break;
    case 0x90:
        if (receive.noteOn)
            receive.noteOn(ch, m.bytes[1], m.bytes[2]);
        break;
    case 0xB0:
        if (receive.controlChange)
            receive.controlChange(ch, m.bytes[1], m.bytes[2]);
        break;
    case 0xC0:
        if (receive.programChange)
            receive.programChange(ch, m.bytes[1]);
        break;
    default: break; // aftertouch, pitch bend: the firmware has no handler on the device either
    }
}

void RoutedUartMidi::setReceiveActions(MidiReceiveActions* actions)
{
    if (actions != nullptr)
        receive = *actions;
}

// As the Arduino MIDI library on the jack: Note On with velocity 0 is a Note Off.
void RoutedUartMidi::read()
{
    Message m;
    if (!router.read(port, m))
        return;
    const uint8_t st = m.bytes[0];
    const uint8_t ch = static_cast<uint8_t>((st & 0x0F) + 1);
    switch (st >= 0xF0 ? st : st & 0xF0)
    {
    case 0xF8:
        if (receive.clock)
            receive.clock();
        break;
    case 0xFA:
        if (receive.start)
            receive.start();
        break;
    case 0xFB:
        if (receive.continueMessage)
            receive.continueMessage();
        break;
    case 0xFC:
        if (receive.stop)
            receive.stop();
        break;
    case 0xF2:
        if (receive.songPosition)
            receive.songPosition(static_cast<unsigned>((m.bytes[1] & 0x7F) | ((m.bytes[2] & 0x7F) << 7)));
        break;
    case 0x90:
        if (m.bytes[2] != 0)
        {
            if (receive.noteOn)
                receive.noteOn(ch, m.bytes[1], m.bytes[2]);
            break;
        }
        [[fallthrough]];
    case 0x80:
        if (receive.noteOff)
            receive.noteOff(ch, m.bytes[1], m.bytes[2]);
        break;
    case 0xB0:
        if (receive.controlChange)
            receive.controlChange(ch, m.bytes[1], m.bytes[2]);
        break;
    case 0xC0:
        if (receive.programChange)
            receive.programChange(ch, m.bytes[1]);
        break;
    default: break;
    }
}

} // namespace midi
} // namespace polypi
