#include "audio/AlsaCards.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>
#include <utility>

namespace polypi::alsa
{
namespace
{
std::string lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s)
{
    size_t b = s.find_first_not_of(" \t");
    size_t e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? "" : s.substr(b, e - b + 1);
}

bool exists(const std::string& path)
{
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0;
}

std::string pcmFor(const Card& c) { return (c.hdmi ? "hdmi:CARD=" : "plughw:CARD=") + c.id + ",DEV=0"; }

// "card1-HDMI-A-2" -> (1, 2); (-1, -1) for anything else.
std::pair<int, int> hdmiConnector(const std::string& name)
{
    const size_t at = name.find("-HDMI-A-");
    if (name.rfind("card", 0) != 0 || at == std::string::npos)
        return { -1, -1 };
    return { std::atoi(name.c_str() + 4), std::atoi(name.c_str() + at + 8) };
}

// Screen on each HDMI-A connector, in connector order: 1 connected, 0 not.
std::vector<int> hdmiScreens(const std::string& drmRoot)
{
    std::vector<std::pair<std::pair<int, int>, int>> found;
    if (DIR* d = ::opendir(drmRoot.c_str()))
    {
        while (const dirent* e = ::readdir(d))
        {
            const auto key = hdmiConnector(e->d_name);
            if (key.first < 0)
                continue;
            std::ifstream in(drmRoot + "/" + e->d_name + "/status");
            std::string status;
            std::getline(in, status);
            found.push_back({ key, trim(status) == "connected" ? 1 : 0 });
        }
        ::closedir(d);
    }
    std::sort(found.begin(), found.end());
    std::vector<int> out;
    for (const auto& f : found)
        out.push_back(f.second);
    return out;
}
} // namespace

std::vector<Card> listCards(const std::string& procRoot, const std::string& drmRoot)
{
    // " 0 [Headphones     ]: bcm2835_headpho - bcm2835 Headphones"
    std::vector<Card> cards;
    std::ifstream in(procRoot + "/cards");
    std::string line;
    while (std::getline(in, line))
    {
        const size_t lb = line.find('['), rb = line.find(']'), colon = line.find("]:"), dash = line.find(" - ");
        if (lb == std::string::npos || rb == std::string::npos || colon == std::string::npos || dash == std::string::npos)
            continue;
        Card c;
        c.index = std::atoi(line.substr(0, lb).c_str());
        c.id = trim(line.substr(lb + 1, rb - lb - 1));
        c.driver = trim(line.substr(colon + 2, dash - colon - 2));
        c.name = trim(line.substr(dash + 3));
        const std::string all = lower(c.id + " " + c.driver);
        c.hdmi = all.find("hdmi") != std::string::npos;
        c.usb = exists(procRoot + "/card" + std::to_string(c.index) + "/usbid") ||
                lower(c.driver).find("usb") != std::string::npos;
        c.headphones = !c.hdmi && !c.usb &&
                       (lower(c.id) == "headphones" || lower(c.driver).rfind("bcm2835", 0) == 0);
        cards.push_back(c);
    }
    const std::vector<int> screens = hdmiScreens(drmRoot);
    const size_t hdmiCards = size_t(std::count_if(cards.begin(), cards.end(), [](const Card& c) { return c.hdmi; }));
    if (hdmiCards > 0 && screens.size() == hdmiCards)
    {
        size_t n = 0;
        for (Card& c : cards)
            if (c.hdmi)
                c.screen = screens[n++];
    }
    return cards;
}

bool isAlias(const std::string& value)
{
    const std::string v = lower(value);
    return v.rfind("hdmi", 0) == 0 || v == "jack" || v == "headphones" || v == "analog" || v == "usb" ||
           v.rfind("card:", 0) == 0 || v.rfind("alsa:", 0) == 0;
}

std::string resolvePcm(const std::string& value, const std::vector<Card>& cards, std::string* why)
{
    const std::string v = lower(value);
    auto nth = [&](auto pred, int n) -> const Card* {
        for (const Card& c : cards)
            if (pred(c) && n-- == 0)
                return &c;
        return nullptr;
    };
    auto fail = [&](const char* msg) {
        if (why != nullptr)
            *why = msg;
        return std::string();
    };
    if (v.rfind("alsa:", 0) == 0)
        return value.substr(5);
    if (v.rfind("card:", 0) == 0)
    {
        const std::string id = lower(value.substr(5));
        for (const Card& c : cards)
            if (lower(c.id) == id || std::to_string(c.index) == id)
                return pcmFor(c);
        return fail("no such sound card");
    }
    if (v == "hdmi")
    {
        // The port with a screen (on a Pi 4 either of two); vc4-hdmi will not open a port without one.
        if (const Card* c = nth([](const Card& k) { return k.hdmi && k.screen == 1; }, 0))
            return pcmFor(*c);
        const Card* c = nth([](const Card& k) { return k.hdmi; }, 0);
        if (c == nullptr)
            return fail("no HDMI sound card (is a monitor connected? vc4-kms-v3d overlay?)");
        return c->screen == 0 ? fail("no screen on any HDMI port") : pcmFor(*c);
    }
    if (v.rfind("hdmi", 0) == 0)
    {
        const int n = std::max(1, std::atoi(v.c_str() + 4)) - 1;
        const Card* c = nth([](const Card& k) { return k.hdmi; }, n);
        return c ? pcmFor(*c) : fail("no such HDMI port with sound");
    }
    if (v == "jack" || v == "headphones" || v == "analog")
    {
        const Card* c = nth([](const Card& k) { return k.headphones; }, 0);
        return c ? pcmFor(*c) : fail("no headphone jack card (dtparam=audio=on in config.txt)");
    }
    if (v == "usb")
    {
        const Card* c = nth([](const Card& k) { return k.usb; }, 0);
        return c ? pcmFor(*c) : fail("no USB sound card plugged in");
    }
    return fail("not an ALSA alias");
}

std::vector<std::string> menuChoices(const std::vector<Card>& cards, bool capture)
{
    std::vector<std::string> out;
    int hdmi = 0;
    for (const Card& c : cards)
        hdmi += c.hdmi ? 1 : 0;
    if (!capture)
    {
        if (hdmi > 0)
            out.push_back("hdmi");
        if (hdmi > 1)
        {
            out.push_back("hdmi1");
            out.push_back("hdmi2");
        }
        if (std::any_of(cards.begin(), cards.end(), [](const Card& c) { return c.headphones; }))
            out.push_back("jack");
    }
    if (std::any_of(cards.begin(), cards.end(), [](const Card& c) { return c.usb; }))
        out.push_back("usb");
    for (const Card& c : cards)
        if (!capture || (!c.hdmi && !c.headphones)) // HDMI and the jack have no capture
            out.push_back("card:" + c.id);
    return out;
}

} // namespace polypi::alsa
