// Sound card names for [audio] device / input_device on Linux: the outputs a Pi user thinks of
// ("hdmi", "jack", "usb") resolved to ALSA PCM names from /proc/asound. SDL's own ALSA device list opens
// raw "hw:" devices: those take no rate/format conversion, and the Pi's HDMI (vc4-hdmi) accepts only
// IEC958 frames there, so HDMI needs the "hdmi:" plugin PCM. No SDL and no libasound here.
#pragma once

#include <string>
#include <vector>

namespace polypi::alsa
{

struct Card
{
    int index = -1;
    std::string id;     // "vc4hdmi", "Headphones", "Device"...
    std::string driver; // "vc4-hdmi", "bcm2835_headpho", "USB-Audio"...
    std::string name;   // long name
    bool hdmi = false;
    bool usb = false;
    bool headphones = false; // the Pi's 3.5 mm jack (bcm2835)
    // HDMI cards: whether a screen is plugged into this port (the DRM connector's status): 1 yes, 0 no,
    // -1 unknown (no KMS connectors, or not as many HDMI connectors as HDMI cards).
    int screen = -1;
};

// Cards from <procRoot>/cards (empty off Linux or without ALSA). The Nth HDMI card is matched with the Nth
// HDMI-A connector in <drmRoot> (vc4hdmi0 = HDMI-A-1, vc4hdmi1 = HDMI-A-2 on a Pi 4/5).
std::vector<Card> listCards(const std::string& procRoot = "/proc/asound", const std::string& drmRoot = "/sys/class/drm");

// True for the names resolvePcm() handles: hdmi, hdmi1, hdmi2, jack (headphones, analog), usb, card:<id>, alsa:<pcm>.
bool isAlias(const std::string& value);

// The ALSA PCM for an alias, or "" if no card fits (why says what is missing).
//   hdmi           hdmi:CARD=<the first HDMI card with a screen>,DEV=0 (the first HDMI card if that is unknown;
//                  none if no port has a screen: vc4-hdmi refuses to play there)
//   hdmiN          hdmi:CARD=<Nth HDMI card>,DEV=0, the port N whether a screen is there or not
//   jack           plughw:CARD=<the bcm2835 headphones card>,DEV=0
//   usb            plughw:CARD=<first USB card>,DEV=0 (playback and capture)
//   card:<id>      that card (hdmi: for an HDMI card, else plughw:)
//   alsa:<pcm>     <pcm> as written (any ALSA PCM, e.g. a dmix or a custom one from ~/.asoundrc)
std::string resolvePcm(const std::string& value, const std::vector<Card>& cards, std::string* why = nullptr);

// The smallest device buffer (frames, SDL's one period of two) the card behind an output plays cleanly with, 0 if any
// will do. output: an ALSA PCM name ("" = ALSA's default device, card 0) or a device name from SDL's list. Only the
// Pi's 3.5 mm output needs one: the VideoCore takes the sound in steps of 10 ms, sometimes two at once, and plays gaps
// when it finds too little queued (docs/audio.md).
int minBufferFrames(const std::string& output, const std::vector<Card>& cards);

// Choices offered in the port menu for this machine's cards: the aliases that resolve, then card:<id>.
std::vector<std::string> menuChoices(const std::vector<Card>& cards, bool capture);

} // namespace polypi::alsa
