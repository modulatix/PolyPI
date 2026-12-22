// Tests of the PolyPI platform pieces that do not need the firmware running.
#include "audio/AlsaCards.h"
#include "audio/CardClock.h"
#include "audio/QueueTarget.h"
#include "platform/ConfigManagerImpl.h"
#include "platform/CrcCalculatorImpl.h"
#include "platform/HardwareGlue.h"
#include "config/IniFile.h"
#include "config/PortConfig.h"
#include "platform/TimerImpl.h"
#include "polypi_irq.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
int failures = 0;
int checks = 0;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++failures;                                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        auto va = (a);                                                                             \
        auto vb = (b);                                                                             \
        if (!(va == vb))                                                                           \
        {                                                                                          \
            ++failures;                                                                            \
            std::ostringstream os;                                                                 \
            os << "'" << va << "' != '" << vb << "'";                                              \
            std::fprintf(stderr, "FAIL %s:%d: %s == %s: %s\n", __FILE__, __LINE__, #a, #b,         \
                         os.str().c_str());                                                        \
        }                                                                                          \
    } while (0)

std::string readFile(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

void writeFile(const std::string& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary) << text;
}

std::string tempDir()
{
    char tmpl[] = "/tmp/polypi-test-XXXXXX";
    const char* dir = mkdtemp(tmpl);
    return dir ? dir : "/tmp";
}

void testIniParse()
{
    polypi::IniFile ini;
    ini.parse("top = 1\n"
              "; comment\n"
              "[Storage]\n"
              "  root = /media/sd  \n"
              "quoted = \"  spaced  \"\n"
              "empty =\n"
              "dup = a\n"
              "dup = b\n"
              "garbage line\n"
              "[audio]\n"
              "# another comment\n"
              "buffer=256\n");
    CHECK_EQ(*ini.get("", "top"), std::string("1"));
    CHECK_EQ(*ini.get("storage", "ROOT"), std::string("/media/sd"));
    CHECK_EQ(*ini.get("storage", "quoted"), std::string("  spaced  "));
    CHECK_EQ(*ini.get("storage", "empty"), std::string());
    CHECK_EQ(*ini.get("storage", "dup"), std::string("b"));
    CHECK_EQ(*ini.get("audio", "buffer"), std::string("256"));
    CHECK(!ini.get("audio", "root"));
    CHECK(!ini.get("video", "x"));
    CHECK_EQ(ini.sections().size(), size_t(3));
    CHECK_EQ(ini.keys("storage").size(), size_t(4));
}

void testIniRoundTrip()
{
    const std::string lf = "; PolyPI\n\n[storage]\nroot = ~/PolyPI ; not a comment\n\n[unknown]\nfoo=bar\n";
    polypi::IniFile ini;
    ini.parse(lf);
    CHECK_EQ(ini.toString(), lf);
    CHECK_EQ(*ini.get("storage", "root"), std::string("~/PolyPI ; not a comment"));

    const std::string crlf = "\xEF\xBB\xBF[a]\r\nx = 1\r\n; c\r\ny=2";
    ini.parse(crlf);
    CHECK(ini.usesCrlf());
    CHECK_EQ(ini.toString(), crlf);
    ini.set("a", "y", "3");
    CHECK_EQ(ini.toString(), std::string("\xEF\xBB\xBF[a]\r\nx = 1\r\n; c\r\ny=3"));
}

void testIniSet()
{
    polypi::IniFile ini;
    ini.parse("; header\n"
              "[storage]\n"
              "  Root =  /old   \n"
              "\n"
              "; audio settings\n"
              "[audio]\n"
              "buffer = 256\n");
    ini.set("STORAGE", "root", "/new path");
    ini.set("storage", "added", "yes");
    ini.set("video", "scale", "2");
    ini.set("", "top", "t");
    ini.set("audio", "pad", " x ");
    CHECK_EQ(ini.toString(), std::string("top = t\n"
                                         "; header\n"
                                         "[storage]\n"
                                         "  Root =  /new path\n"
                                         "added = yes\n"
                                         "\n"
                                         "; audio settings\n"
                                         "[audio]\n"
                                         "buffer = 256\n"
                                         "pad = \" x \"\n"
                                         "\n"
                                         "[video]\n"
                                         "scale = 2\n"));
    polypi::IniFile again;
    again.parse(ini.toString());
    CHECK_EQ(*again.get("audio", "pad"), std::string(" x "));
    CHECK_EQ(*again.get("storage", "root"), std::string("/new path"));

    CHECK(ini.remove("storage", "added"));
    CHECK(!ini.remove("storage", "added"));
    CHECK(!ini.has("storage", "added"));

    polypi::IniFile empty;
    empty.set("storage", "root", "/x");
    CHECK_EQ(empty.toString(), std::string("[storage]\nroot = /x\n"));
}

void testPortConfig()
{
    const std::string dir = tempDir();
    setenv("XDG_CONFIG_HOME", (dir + "/xdg").c_str(), 1);

    // Explicit path that exists
    const std::string explicitPath = dir + "/my.ini";
    writeFile(explicitPath, "; mine\n[storage]\nroot = ~/sd\n[log]\nlevel = debug\n[x]\nflag = on\nnum = 0x10\nbad = 1z\n");
    polypi::PortConfig config;
    CHECK(config.load(explicitPath));
    CHECK_EQ(config.path(), explicitPath);
    CHECK_EQ(config.getPath("storage", "root"), polypi::homeDir() + "/sd");
    CHECK_EQ(config.getString("log", "level"), std::string("debug"));
    CHECK_EQ(config.getString("log", "file", "def"), std::string("def"));
    CHECK(config.getBool("x", "flag", false));
    CHECK_EQ(config.getInt("x", "num", 0), 16L);
    CHECK_EQ(config.getInt("x", "bad", 7), 7L);

    // set() saves in place and keeps the rest
    CHECK(config.set("storage", "root", "/media/usb"));
    CHECK_EQ(readFile(explicitPath),
             std::string("; mine\n[storage]\nroot = /media/usb\n[log]\nlevel = debug\n[x]\nflag = on\nnum = 0x10\nbad = 1z\n"));

    // Explicit path that does not exist: created on first set()
    const std::string fresh = dir + "/sub/dir/new.ini";
    polypi::PortConfig freshConfig;
    CHECK(freshConfig.load(fresh));
    CHECK_EQ(freshConfig.path(), fresh);
    CHECK(freshConfig.set("storage", "root", "/a"));
    polypi::IniFile reread;
    CHECK(reread.load(fresh));
    CHECK_EQ(*reread.get("storage", "root"), std::string("/a"));

    // Search order: user file (XDG) is found when there is no explicit path
    // (/boot/firmware/polypi.ini is assumed absent on the test machine)
    const std::string user = polypi::PortConfig::userConfigPath();
    CHECK_EQ(user, dir + "/xdg/polypi/polypi.ini");
    auto paths = polypi::PortConfig::searchPaths("");
    CHECK_EQ(paths.size(), size_t(3));
    CHECK_EQ(paths[0], std::string("/boot/firmware/polypi.ini"));
    CHECK_EQ(paths[1], user);
    CHECK_EQ(paths[2], std::string("/etc/polypi.ini"));

    polypi::PortConfig noFile;
    if (access("/boot/firmware/polypi.ini", F_OK) != 0 && access("/etc/polypi.ini", F_OK) != 0)
    {
        CHECK(noFile.load());
        CHECK(noFile.path().empty());
        CHECK(noFile.set("video", "scale", "2")); // goes to the user path
        CHECK_EQ(noFile.path(), user);
        polypi::PortConfig found;
        CHECK(found.load());
        CHECK_EQ(found.path(), user);
        CHECK_EQ(found.getInt("video", "scale", 1), 2L);
    }

    // Unwritable file: the config moves to the user path
    const std::string ro = dir + "/ro/polypi.ini";
    polypi::makeDirs(dir + "/ro");
    writeFile(ro, "[keep]\nme = 1\n");
    chmod((dir + "/ro").c_str(), 0555);
    if (access(ro.c_str(), W_OK) != 0 || getuid() != 0)
    {
        polypi::PortConfig roConfig;
        CHECK(roConfig.load(ro));
        CHECK(roConfig.set("storage", "root", "/b"));
        if (getuid() != 0)
        {
            CHECK_EQ(roConfig.path(), user);
            polypi::IniFile moved;
            CHECK(moved.load(user));
            CHECK_EQ(*moved.get("keep", "me"), std::string("1"));
            CHECK_EQ(*moved.get("storage", "root"), std::string("/b"));
        }
    }
    chmod((dir + "/ro").c_str(), 0755);

    CHECK_EQ(polypi::expandUser("~"), polypi::homeDir());
    CHECK_EQ(polypi::expandUser("/abs/~x"), std::string("/abs/~x"));
    CHECK_EQ(polypi::parentDir("/a/b/c.ini"), std::string("/a/b"));
    CHECK_EQ(polypi::parentDir("/c.ini"), std::string("/"));
    CHECK_EQ(polypi::parentDir("c.ini"), std::string("."));
}

void testCrc()
{
    const char* s = "123456789";
    CHECK_EQ(CrcCalculatorImpl::crc32(reinterpret_cast<const uint8_t*>(s), 9), 0xCBF43926u);
    CrcCalculatorImpl crc;
    CHECK_EQ(crc.calculate32bitCrc(reinterpret_cast<const uint8_t*>(s), 0), 0u);
}

void testConfigManager()
{
    const std::string dir = tempDir();
    ConfigManagerImpl cm;
    cm.init(dir + "/state/config.bin");
    uint8_t buf[16] = {};
    CHECK(!cm.readData(0, buf, 16)); // no file yet
    uint8_t data[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    cm.writeData(4, data, 8);
    CHECK(cm.readData(4, buf, 8));
    CHECK(std::memcmp(buf, data, 8) == 0);
    CHECK(cm.readData(0, buf, 12));
    CHECK(buf[0] == 0 && buf[4] == 1);
    CHECK(!cm.readData(8, buf, 16)); // past the end
}

std::atomic<int> clockFired{ 0 };
void onClock()
{
    ++clockFired;
}

void testTimer()
{
    TimerImpl timer;
    uint32_t m0 = timer.micros();
    timer.delay(20);
    uint32_t dt = timer.micros() - m0;
    CHECK(dt >= 19000 && dt < 200000);
    CHECK(timer.clockCyclesPerUs() == 1000);

    clockFired = 0;
    timer.scheduleMidiClockUs(2, onClock); // immediate
    CHECK_EQ(clockFired.load(), 1);

    auto t0 = std::chrono::steady_clock::now();
    timer.scheduleMidiClockUs(5000, onClock);
    while (clockFired.load() < 2 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1))
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    auto took = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK_EQ(clockFired.load(), 2);
    CHECK(took >= 5000 && took < 100000);

    // Replacing a pending callback fires the old one at once; cancel drops it.
    timer.scheduleMidiClockUs(100000, onClock);
    timer.scheduleMidiClockUs(100000, onClock);
    CHECK_EQ(clockFired.load(), 3);
    timer.cancelMidiClock();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK_EQ(clockFired.load(), 3);

    // A callback is held back while another thread is "inside a critical section".
    polypi::globalInterruptLock().lock();
    timer.scheduleMidiClockUs(1000, onClock);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(clockFired.load(), 3);
    polypi::globalInterruptLock().unlock();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(clockFired.load(), 4);
    timer.shutdown();
}

void testAudioInterrupt()
{
    enableAudioInterrupt(); // unbalanced enable: ignored, as on the device
    disableAudioInterrupt();
    disableAudioInterrupt();
    std::atomic<bool> got{ false };
    std::thread other([&] {
        got = polypi::globalInterruptLock().try_lock();
        if (got)
            polypi::globalInterruptLock().unlock();
    });
    other.join();
    CHECK(!got.load());
    enableAudioInterrupt();
    enableAudioInterrupt();
    enableAudioInterrupt(); // extra: ignored
    std::thread again([&] {
        got = polypi::globalInterruptLock().try_lock();
        if (got)
            polypi::globalInterruptLock().unlock();
    });
    again.join();
    CHECK(got.load());
}
// [audio] device = hdmi on a Pi 4: the port with the screen (a /proc/asound and /sys/class/drm made up).
void testAlsaHdmiPorts()
{
    namespace alsa = polypi::alsa;
    const std::string root = tempDir(), proc = root + "/asound", drm = root + "/drm";
    ::mkdir(proc.c_str(), 0777);
    ::mkdir(drm.c_str(), 0777);
    writeFile(proc + "/cards", " 0 [vc4hdmi0       ]: vc4-hdmi - vc4-hdmi-0\n                      vc4-hdmi-0\n"
                               " 1 [vc4hdmi1       ]: vc4-hdmi - vc4-hdmi-1\n                      vc4-hdmi-1\n");
    auto connector = [&](const char* name, const char* status) {
        ::mkdir((drm + "/" + name).c_str(), 0777);
        writeFile(drm + "/" + name + "/status", std::string(status) + "\n");
    };
    connector("card1-HDMI-A-1", "disconnected");
    connector("card1-HDMI-A-2", "connected");
    connector("card1-Writeback-1", "unknown");
    auto cards = alsa::listCards(proc, drm);
    CHECK_EQ(cards.size(), size_t(2));
    CHECK_EQ(cards[0].screen, 0);
    CHECK_EQ(cards[1].screen, 1);
    CHECK_EQ(alsa::resolvePcm("hdmi", cards), std::string("hdmi:CARD=vc4hdmi1,DEV=0"));
    CHECK_EQ(alsa::resolvePcm("hdmi1", cards), std::string("hdmi:CARD=vc4hdmi0,DEV=0"));
    CHECK_EQ(alsa::resolvePcm("HDMI2", cards), std::string("hdmi:CARD=vc4hdmi1,DEV=0"));
    CHECK_EQ(alsa::resolvePcm("hdmi3", cards), std::string());
    // Both screens: the first port. None: no PCM (the default device takes over).
    writeFile(drm + "/card1-HDMI-A-1/status", "connected\n");
    CHECK_EQ(alsa::resolvePcm("hdmi", alsa::listCards(proc, drm)), std::string("hdmi:CARD=vc4hdmi0,DEV=0"));
    writeFile(drm + "/card1-HDMI-A-1/status", "disconnected\n");
    writeFile(drm + "/card1-HDMI-A-2/status", "disconnected\n");
    std::string why;
    CHECK_EQ(alsa::resolvePcm("hdmi", alsa::listCards(proc, drm), &why), std::string());
    CHECK_EQ(why, std::string("no screen on any HDMI port"));
    // No KMS connectors to go by (or not one per card): the first HDMI card, as before.
    cards = alsa::listCards(proc, root + "/no-drm");
    CHECK_EQ(cards[1].screen, -1);
    CHECK_EQ(alsa::resolvePcm("hdmi", cards), std::string("hdmi:CARD=vc4hdmi0,DEV=0"));
    const auto choices = alsa::menuChoices(cards, false);
    CHECK(std::find(choices.begin(), choices.end(), "hdmi1") != choices.end());
    CHECK(std::find(choices.begin(), choices.end(), "hdmi2") != choices.end());
}

// The Pi's 3.5 mm output needs a big buffer, however it is named; other cards take any.
void testAlsaMinBuffer()
{
    namespace alsa = polypi::alsa;
    const std::string root = tempDir(), proc = root + "/asound";
    ::mkdir(proc.c_str(), 0777);
    const std::string jack = "[Headphones     ]: bcm2835_headpho - bcm2835 Headphones\n                      bcm2835 Headphones\n";
    const std::string hdmi = "[vc4hdmi        ]: vc4-hdmi - vc4-hdmi\n                      vc4-hdmi\n";
    writeFile(proc + "/cards", " 0 " + jack + " 1 " + hdmi);
    auto cards = alsa::listCards(proc, root + "/no-drm");
    CHECK_EQ(cards.size(), size_t(2));
    CHECK_EQ(alsa::minBufferFrames(alsa::resolvePcm("jack", cards), cards), 1152);
    CHECK_EQ(alsa::minBufferFrames(alsa::resolvePcm("card:0", cards), cards), 1152);
    for (const char* output : { "", "default", "hw:0", "plughw:0,0", "hw:Headphones", "default:CARD=Headphones",
                                "bcm2835 Headphones:bcm2835 Headphones" })
        CHECK_EQ(alsa::minBufferFrames(output, cards), 1152);
    for (const char* output : { "hw:1", "plughw:1,0", "vc4-hdmi:MAI PCM i2s-hifi-0", "myplug" })
        CHECK_EQ(alsa::minBufferFrames(output, cards), 0);
    CHECK_EQ(alsa::minBufferFrames(alsa::resolvePcm("hdmi", cards), cards), 0);
    // ALSA's default device is card 0: here HDMI.
    writeFile(proc + "/cards", " 0 " + hdmi + " 1 " + jack);
    cards = alsa::listCards(proc, root + "/no-drm");
    CHECK_EQ(alsa::minBufferFrames("", cards), 0);
    CHECK_EQ(alsa::minBufferFrames("hw:1", cards), 1152);
    CHECK_EQ(alsa::minBufferFrames("", {}), 0);
}

// The sound queue follows what the card asks for in one go: up at once, down when a burst does not come again.
void testQueueTarget()
{
    constexpr int64_t ms = 1'000'000;
    polypi::QueueTarget q;
    int64_t t = 1000 * ms;
    // Requests of `frames` (in parts, as SdlAudio pulls them) every `periodMs` for `seconds`; how often the queue grew.
    auto run = [&](std::initializer_list<int> parts, double periodMs, double seconds) {
        int grew = 0;
        for (const int64_t end = t + int64_t(seconds * 1e9); t < end; t += int64_t(periodMs * 1e6))
        {
            int i = 0;
            for (int frames : parts)
                grew += q.request(frames, t + 100'000 * i++) ? 1 : 0;
        }
        return grew;
    };

    // ALSA: SDL fills both periods at the start, then asks for one at a time.
    q.reset(512);
    CHECK_EQ(q.frames(), 640);
    CHECK_EQ(run({ 512, 512 }, 11.6, 0.01), 1);
    CHECK_EQ(q.frames(), 1152);
    CHECK_EQ(run({ 512 }, 11.6, 1.9), 0);
    CHECK_EQ(q.frames(), 1152);
    CHECK_EQ(run({ 512 }, 11.6, 0.3), 0);
    CHECK_EQ(q.frames(), 640);
    CHECK_EQ(run({ 512 }, 11.6, 60), 0);
    CHECK_EQ(q.frames(), 640);
    CHECK_EQ(q.burst(), 512);
    // An underrun of the card (both periods again): up at once, down again only after four times as long.
    CHECK_EQ(run({ 512, 512 }, 11.6, 0.01), 1);
    CHECK_EQ(q.frames(), 1152);
    CHECK_EQ(run({ 512 }, 11.6, 7.8), 0);
    CHECK_EQ(q.frames(), 1152);
    CHECK_EQ(run({ 512 }, 11.6, 0.5), 0);
    CHECK_EQ(q.frames(), 640);

    // The Pi's 3.5 mm output: 1152 frames come as 1024 + 128.
    q.reset(1152);
    run({ 1024, 128, 1024, 128 }, 26.1, 0.02);
    CHECK_EQ(q.frames(), 2432);
    CHECK_EQ(run({ 1024, 128 }, 26.1, 3), 0);
    CHECK_EQ(q.frames(), 1280);
    CHECK_EQ(q.burst(), 1152);

    // CoreAudio at 48 kHz: two requests in a row all the time - it never goes down.
    q.reset(256);
    CHECK_EQ(run({ 256, 256 }, 11.6, 60), 1);
    CHECK_EQ(q.frames(), 640);

    // A card that bursts every 5 s: a wrong step down costs a gap, so they get rare (2, 8, 32... s).
    q.reset(256);
    int grew = 0;
    for (int i = 0; i < 120; ++i)
        grew += run({ 256, 256 }, 5.8, 0.005) + run({ 256 }, 5.8, 5);
    CHECK_EQ(grew, 2);
    CHECK_EQ(q.frames(), 640);

    // A very small buffer keeps two blocks to spare after a burst; the biggest one fits the ring.
    q.reset(128);
    run({ 128, 128 }, 2.9, 0.002);
    run({ 128 }, 2.9, 5);
    CHECK_EQ(q.frames(), 384);
    q.reset(4096);
    run({ 1024, 1024, 1024, 1024, 1024, 1024, 1024, 1024 }, 92.9, 1);
    CHECK_EQ(q.frames(), polypi::QueueTarget::kMost);
}

// When a frame is heard, from SDL's requests alone, against a made-up ALSA card.
void testCardClock()
{
    // The card plays at 44100 * (1 + ppm) and tells its position every stepMs; SDL looks every 5 ms and a bit and asks
    // when a period is free. Returns the biggest error (ms) of heardNs() over the requests after `settle` seconds.
    struct Card
    {
        int period;
        double stepMs, ppm;
        double startLateMs = 0; // from the first frame it gets until it plays
        polypi::CardClock clock;
        double t = 1000, started = 0; // ms
        int64_t given = 0, base = 0, queued = 0; // frames: got, got before it (re)started, taken from the queue
        uint32_t seed = 1;
        double low = 0, high = 0;

        double rate() const { return 44.1 * (1 + ppm / 1e6); }
        int64_t held(double at) const
        {
            const double told = stepMs > 0 ? started + std::floor((at - started) / stepMs) * stepMs : at;
            return given - base - int64_t(std::max(0.0, told - started) * rate());
        }
        void ask(bool settled, int silent = 0)
        {
            clock.request(int64_t(t * 1e6));
            const double heard = started + (given - base) / rate();
            const double error = clock.heardNs(queued) / 1e6 - heard;
            if (settled)
                low = std::min(low, error), high = std::max(high, error);
            clock.took(period, silent);
            given += period;
            queued += period - silent;
        }
        void fill() // an empty card: both periods
        {
            started = t + startLateMs;
            base = given;
            ask(false);
            t += 0.1;
            ask(false);
        }
        void run(double seconds, double settle)
        {
            low = high = 0;
            for (const double from = t; t < from + seconds * 1000;)
            {
                seed = seed * 1103515245 + 12345;
                t += 5.05 + (seed >> 16) % 100 / 400.0;
                if (2 * period - held(t) >= period)
                    ask(t > from + settle * 1000);
            }
        }
    };
    // A card that tells its position in steps of 10 ms is rarely asked exactly when a period gets free: up to 1.7 ms late.
    for (const double ppm : { 0.0, 80.0, -80.0 })
        for (const double step : { 0.0, 10.0 })
        {
            Card c{ step > 0 ? 1152 : 512, step, ppm, step > 0 ? 6.0 : 0.0, {} };
            c.clock.reset(c.period);
            CHECK(!c.clock.known());
            c.fill();
            CHECK(c.clock.known());
            c.run(60, 1.1);
            CHECK(c.low > -3 && c.high < 3);
            c.run(120, 0);
            CHECK(c.low > -2 && c.high < 2);
            // The card runs dry for 70 ms: right again a second later.
            c.t += 70 + c.held(c.t) / c.rate();
            c.fill();
            c.run(30, 1.1);
            CHECK(c.low > -3 && c.high < 3);
            // The queue was short: 100 frames of silence put everything after them off.
            c.t = c.started + (c.given - c.base - c.period) / c.rate() + 5;
            c.ask(true, 100);
            c.run(30, 0);
            CHECK(c.low > -2 && c.high < 2);
        }
}

} // namespace

int main()
{
    testIniParse();
    testIniRoundTrip();
    testIniSet();
    testPortConfig();
    testCrc();
    testConfigManager();
    testTimer();
    testAudioInterrupt();
    testAlsaHdmiPorts();
    testAlsaMinBuffer();
    testQueueTarget();
    testCardClock();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
