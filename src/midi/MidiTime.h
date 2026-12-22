// When an outgoing MIDI event should leave the Pi.
//
// The firmware produces MIDI on the audio render thread (notes, with the block it renders) and on the
// MIDI clock timer (Timer::scheduleMidiClockUs: the clock pulse at its exact offset inside that block).
// The render thread runs ahead of the sound card by the queued audio (ring + device buffer), so a
// note sent "now" would be heard from the synth before the tracker's own sound. The router delays each
// event by the lead of the block it belongs to: due = now + audio lead (AudioRenderer::midiLeadNs()). The clock timer
// knows the planned time of its pulse and sets it for the callback (ScopedEventTime), so a pulse that
// fires early (replaced by the next block's pulse) or late keeps its place on the time line.
#pragma once

#include <cstdint>

namespace polypi
{
namespace midi
{

// Monotonic clock (steady_clock), ns.
int64_t nowNs();

// The render thread, once per block: how far ahead of the sound card it renders (0: no audio).
void setAudioLeadNs(int64_t leadNs);
int64_t audioLeadNs();

// Off: events leave as soon as they are produced ([midi] align_to_audio).
void setAlignToAudio(bool on);
bool alignToAudio();

// The due time of an event produced now on this thread.
int64_t eventDueNs();

// For the duration of a scope, events produced on this thread are due at a given time.
class ScopedEventTime
{
  public:
    explicit ScopedEventTime(int64_t dueNs);
    ~ScopedEventTime();
    ScopedEventTime(const ScopedEventTime&) = delete;
    ScopedEventTime& operator=(const ScopedEventTime&) = delete;

  private:
    int64_t previous;
};

} // namespace midi
} // namespace polypi
