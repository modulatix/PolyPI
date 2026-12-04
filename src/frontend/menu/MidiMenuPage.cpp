// The "MIDI" page of the port settings menu: devices (In / Out / Clock out, live), the clock
// master, the channel table (MIDI track -> synth), Panic. Everything applies at once and is saved to
// [midi] by the router (MidiRouter.h).
#include "platform/PlatformImpl.h"
#include "frontend/menu/PortMenuPages.h"

#include "midi/MidiRouter.h"
#include "midi/MidiTime.h"

#include <algorithm>

namespace polypi
{
namespace
{
using midi::DeviceInfo;
using midi::InMode;
using midi::Router;

constexpr int64_t kBlinkNs = 150'000'000; // an activity mark stays lit this long

std::string deviceLabel(const DeviceInfo& d)
{
    return std::to_string(d.number) + " " + d.name;
}

// "Ch N": which devices get MIDI channel N. None checked = every device whose Out takes the port.
class ChannelRow final : public menu::Row
{
  public:
    ChannelRow(int channel, Router& router, const std::vector<DeviceInfo>& devices)
      : Row("Ch " + std::to_string(channel)), channel(channel), router(router), devices(devices)
    {
        help = "Devices for MIDI channel " + std::to_string(channel) +
               " (MIDI track/instrument " + std::to_string(channel) + "). None checked: all by Out.";
    }

    std::string value() const override
    {
        const std::vector<std::string> ids = router.channelDevices(channel);
        if (ids.empty())
            return "all (by Out)";
        std::string s;
        for (const std::string& id : ids)
        {
            auto it = std::find_if(devices.begin(), devices.end(), [&](const DeviceInfo& d) { return d.id == id; });
            s += (s.empty() ? "" : ", ") + (it != devices.end() ? deviceLabel(*it) : id);
        }
        return s;
    }

    bool activate(menu::Menu& m) override
    {
        std::vector<std::string> names;
        std::vector<bool> on;
        const std::vector<std::string> ids = router.channelDevices(channel);
        std::vector<std::string> order;
        for (const DeviceInfo& d : devices)
        {
            if (d.connected && !d.canOut)
                continue;
            names.push_back(deviceLabel(d) + (d.connected ? "" : " (away)"));
            on.push_back(std::find(ids.begin(), ids.end(), d.id) != ids.end());
            order.push_back(d.id);
        }
        if (names.empty())
        {
            m.message("Channel " + std::to_string(channel), "No MIDI output devices yet.");
            return true;
        }
        Router& r = router;
        const int ch = channel;
        m.pickMany("Channel " + std::to_string(channel) + " -> devices", names, on,
                   [&r, ch, order](const std::vector<bool>& picked) {
                       std::vector<std::string> chosen;
                       for (size_t i = 0; i < picked.size() && i < order.size(); ++i)
                           if (picked[i])
                               chosen.push_back(order[i]);
                       r.setChannelDevices(ch, chosen);
                   });
        return true;
    }

  private:
    int channel;
    Router& router;
    const std::vector<DeviceInfo>& devices; // the page's snapshot
};

class MidiPage final : public menu::Page
{
  public:
    explicit MidiPage(PortMenuContext& ctx) : Page("MIDI"), router(ctx.platform.midi()) {}

    void onShow(menu::Menu&) override { invalidate(); }

    void update(menu::Menu& m, uint32_t) override
    {
        if (router.version() != shownVersion)
        {
            invalidate();
            return;
        }
        snapshot = router.devices();
        // Repaint while an activity mark is lit (and once more when it goes out).
        const int64_t now = midi::nowNs();
        bool lit = false;
        for (const DeviceInfo& d : snapshot)
            lit |= now - d.lastInNs < kBlinkNs || now - d.lastOutNs < kBlinkNs;
        const Router::Activity a = router.activity();
        if (lit || wasLit || a.in != shownIn || a.out != shownOut)
            m.touch();
        wasLit = lit;
        shownIn = a.in;
        shownOut = a.out;
    }

    void build(menu::Menu&) override
    {
        shownVersion = router.version();
        snapshot = router.devices();
        const bool on = router.running();

        int connected = 0;
        for (const DeviceInfo& d : snapshot)
            connected += d.connected && !d.own;
        heading(on ? "Devices (" + std::to_string(connected) + " connected)" : "Devices (MIDI is off)");
        if (snapshot.empty())
            info(on ? "No MIDI devices" : "No MIDI backend", [on] {
                return std::string(on ? "plug in a USB MIDI device" : "[midi] backend = alsa / virtual");
            });
        for (const DeviceInfo& d : snapshot)
            addDevice(d);

        heading("Clock in");
        choice(
          "Clock master",
          [this] {
              std::vector<std::string> o{ "none" };
              for (const DeviceInfo& d : snapshot)
                  o.push_back(deviceLabel(d));
              return o;
          },
          [this] {
              const std::string id = router.clockMaster();
              for (size_t i = 0; i < snapshot.size(); ++i)
                  if (snapshot[i].id == id)
                      return static_cast<int>(i) + 1;
              return 0;
          },
          [this](int i) { router.setClockMaster(i <= 0 || i > static_cast<int>(snapshot.size()) ? std::string() : snapshot[i - 1].id); })
          .withHelp("Clock, start/stop and song position come only from this device (Config > MIDI > Clock in: USB/DIN).");

        heading("Channels -> devices (MIDI track N plays on channel N)");
        for (int ch = 1; ch <= 16; ++ch)
            add(std::make_unique<ChannelRow>(ch, router, snapshot));

        heading("Actions");
        action("Panic: all notes off", [this](menu::Menu& m) {
            router.panic();
            m.setStatus("All notes off sent to every MIDI output");
        }).withHelp("Note offs for what is sounding, then All Sound Off / All Notes Off on all 16 channels.");

        heading("Backend");
        info("MIDI", [this] { return router.backendDescription(); });
        info("Tracker side", [] { return std::string("Config > MIDI: notes/clock out to USB or DIN = the Out below"); });
    }

  private:
    void addDevice(const DeviceInfo& d)
    {
        std::string title = deviceLabel(d);
        if (d.own)
            title += "  - other programs";
        if (!d.connected)
            title += "  - not connected";
        else if (d.clockMaster)
            title += "  - clock master";
        heading(title);
        const std::string id = d.id;
        auto live = [this, id]() -> const DeviceInfo* {
            for (const DeviceInfo& x : snapshot)
                if (x.id == id)
                    return &x;
            return nullptr;
        };
        if (d.canIn || !d.connected)
            choice(
              "In",
              [] { return std::vector<std::string>{ "off", "USB port", "DIN port" }; },
              [live] {
                  const DeviceInfo* x = live();
                  return x ? static_cast<int>(x->settings.in) : 0;
              },
              [this, id](int i) { router.setIn(id, static_cast<InMode>(std::clamp(i, 0, 2))); })
              .withNote([live] {
                  const DeviceInfo* x = live();
                  return x && midi::nowNs() - x->lastInNs < kBlinkNs ? std::string("<< in") : std::string();
              })
              .withHelp("Notes, CC and program changes from this device arrive on the tracker's USB or DIN port.");
        if (d.canOut || !d.connected)
        {
            choice(
              "Out",
              [] { return std::vector<std::string>{ "off", "USB port", "DIN port", "USB + DIN" }; },
              [live] {
                  const DeviceInfo* x = live();
                  return x ? static_cast<int>(x->settings.out & 3) : 0;
              },
              [this, id](int i) { router.setOut(id, static_cast<uint8_t>(std::clamp(i, 0, 3))); })
              .withNote([live] {
                  const DeviceInfo* x = live();
                  return x && midi::nowNs() - x->lastOutNs < kBlinkNs ? std::string("out >>") : std::string();
              })
              .withHelp("What the tracker sends on these ports goes to this device (narrowed by the channel table).");
            toggle(
              "Clock out",
              [live] {
                  const DeviceInfo* x = live();
                  return x && x->settings.clock;
              },
              [this, id](bool v) { router.setClock(id, v); })
              .withHelp("MIDI clock and start/stop to this device (Config > MIDI > Clock out must not be Off).");
        }
        if (!d.connected)
            action("Forget this device", [this, id, name = d.name](menu::Menu& m) {
                m.confirm("Forget", "Forget " + name + " and its settings?", [this, id] { router.forget(id); });
            });
    }

    Router& router;
    std::vector<DeviceInfo> snapshot;
    uint32_t shownVersion = 0;
    uint64_t shownIn = 0, shownOut = 0;
    bool wasLit = false;
};
} // namespace

std::unique_ptr<menu::Page> makeMidiPage(PortMenuContext& ctx)
{
    return std::make_unique<MidiPage>(ctx);
}

} // namespace polypi
