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
};

// Cards from <procRoot>/cards (empty off Linux or without ALSA).
std::vector<Card> listCards(const std::string& procRoot = "/proc/asound");

// True for the names resolvePcm() handles: hdmi, hdmi2, jack (headphones, analog), usb, card:<id>, alsa:<pcm>.
bool isAlias(const std::string& value);

// The ALSA PCM for an alias, or "" if no card fits (why says what is missing).
//   hdmi / hdmiN   hdmi:CARD=<Nth HDMI card>,DEV=0
//   jack           plughw:CARD=<the bcm2835 headphones card>,DEV=0
//   usb            plughw:CARD=<first USB card>,DEV=0 (playback and capture)
//   card:<id>      that card (hdmi: for an HDMI card, else plughw:)
//   alsa:<pcm>     <pcm> as written (any ALSA PCM, e.g. a dmix or a custom one from ~/.asoundrc)
std::string resolvePcm(const std::string& value, const std::vector<Card>& cards, std::string* why = nullptr);

// Choices offered in the port menu for this machine's cards: the aliases that resolve, then card:<id>.
std::vector<std::string> menuChoices(const std::vector<Card>& cards, bool capture);

} // namespace polypi::alsa
