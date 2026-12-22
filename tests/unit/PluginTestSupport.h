// The firmware with the audio pipeline and a WAV file as the sound card (no SDL), and what the plugin tests do
// with it: notes on a synth part, levels of what came out.
#pragma once

#include "audio/AudioFiles.h"
#include "audio/AudioRenderer.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"
#include "Synth.h"

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace plugintest
{
extern const char* kTag;
extern int failures;

#define EXPECT(cond)                                                                                \
    do                                                                                              \
    {                                                                                               \
        if (!(cond))                                                                                \
        {                                                                                           \
            ++::plugintest::failures;                                                               \
            PLOG_E(::plugintest::kTag, "FAIL %s:%d: %s", __FILE__, __LINE__, #cond);                 \
        }                                                                                           \
        else                                                                                        \
            PLOG_I(::plugintest::kTag, "ok: %s", #cond);                                             \
    } while (0)

// Starts the firmware on a card and waits for the pattern editor; the log goes to <out>/<logName>. pluginsDir:
// instead of the plugin files next to the program (PlatformImpl::Options).
Synth& boot(const std::string& card, const std::string& out, const char* logName,
            std::optional<std::string> pluginsDir = std::nullopt);
PlatformImpl& platform();
polypi::WavDevice& device();
void step();
void runFor(double seconds);
uint8_t waitFileManager(const char* what, double timeoutSeconds = 60);
// Stops the sound, prints PASS or FAILED and ends the program (the firmware has no shutdown).
[[noreturn]] void finish();

struct Level
{
    double rms = 0;
    double mean = 0; // an offset: of a sound that builds up on itself
    int peak = 0;
    size_t clipped = 0; // samples at full scale
};
Level measure(const int16_t* s, size_t samples);
// What the "sound card" got between two frame numbers (stereo).
std::vector<int16_t> cardOutput(const std::string& out, uint64_t from, uint64_t to);
void writeWav(const std::string& path, const std::vector<int16_t>& stereo);
bool writeStereo(const std::string& path, const std::vector<float>& l, const std::vector<float>& r);

constexpr int kPart = 0;                                  // the synth part the tests play
std::string engineList(Synth& synth);                     // "CHIP (8), OXIDE (100)"
int engineId(Synth& synth, const std::string& code);      // type id, -1 if it is not in the list
bool selectEngine(Synth& synth, int typeId);              // on kPart, 4 voices; the other parts off
void writeSynthLine();                                    // 16 steps for kPart into the current pattern
// Plays the line; pass: something to hear, nothing clipped. Written to <out>/<label>.wav.
Level playEngine(const char* label, const std::string& out, double seconds, bool audible = true);
} // namespace plugintest
