// The SGTL5000 codec in software. What the firmware sets on the chip that changes what you hear is
// applied by the audio render thread (AudioRenderer): headphone volume (the chip's analog volume curve,
// 0.5 dB per step), headphone mute, headphone source (output or input monitor) and the line-in ADC gain.
// The chip's DSP (auto volume, bass enhance, EQ, surround) is not emulated: the calls are accepted and
// remembered only. Setters run on the main thread, getters on the render thread (atomics).
#pragma once

#include "Platform.h"

#include <atomic>

class Sgtl5000Impl final : public Sgtl5000
{
  public:
    void init() override {}
    void setInputType(InputType type) override { input = type; }
    void setHeadphoneSource(HeadphoneSource source) override { monitorInput = source == kAudioInput; }
    void setLineInLevel(int level) override;
    void setMicGain(int gainDb) override { micGainDb = gainDb; }
    void setHeadphoneMuted(bool m) override { muted = m; }
    void setMasterVolume(float v) override;
    void setAutoVolumeEnabled(bool) override {}
    void configureAutoVolume(AutoVolumeParams*) override {}
    void setEnhanceBassEnabled(bool) override {}
    void configureEnhanceBass(EnhanceBassParams*) override {}
    void setEqualizerType(EqualizerType) override {}
    void configureFiveBandEqualizer(float*) override {}
    void enableSurroundSound(bool) override {}
    void configureSurroundSound(SurroundSoundParams*) override {}
    void enableHardwareProcessor(bool) override {}

    // Volume as the firmware set it (0..1) and the linear output gain it means (0 = muted).
    float masterVolume() const { return volume.load(std::memory_order_relaxed); }
    float outputGain() const { return gain.load(std::memory_order_relaxed); }
    bool isHeadphoneMuted() const { return muted.load(std::memory_order_relaxed); }
    // Headphones play the input (codec monitor) instead of the firmware's output.
    bool isMonitoringInput() const { return monitorInput.load(std::memory_order_relaxed); }
    // Linear gain of the line-in ADC stage (1.0 = 0 dB); 1.0 for the mic input (see docs/audio.md).
    float inputGain() const;
    InputType inputType() const { return input.load(std::memory_order_relaxed); }

    // The chip's headphone curve: register = map(volume, 0.01..1 -> 0x7F..0x00), gain = 12 - 0.5 * reg
    // dB; volume 0 mutes. The firmware's default volume (81) is register 0x18 = 0 dB.
    static float volumeToGain(float volume);

  private:
    std::atomic<float> volume{ 0.81f };
    std::atomic<float> gain{ 1.0f };
    std::atomic<float> lineInGain{ 1.0f };
    std::atomic<int> micGainDb{ 0 };
    std::atomic<bool> muted{ false };
    std::atomic<bool> monitorInput{ false };
    std::atomic<InputType> input{ kLineIn };
};
