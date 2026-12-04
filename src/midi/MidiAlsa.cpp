// ALSA sequencer backend (Linux): client "PolyPI", one duplex port "PolyPI".
//  - Devices: every port of other clients that can be read or written (USB MIDI devices through
//    snd-usb-audio, software synths), except the system client, "Midi Through" and ourselves.
//  - Input: snd_seq_connect_from(device -> our port) for the ports the router listens to; events from
//    a sender that is not a listed device (a program connected to our port) come with handle 0.
//  - Output: events sent directly to the device port (no subscription needed); the virtual port's
//    subscribers (other programs) get events sent to handle kVirtualHandle.
//  - Hot plug: we subscribe to System:Announce (PORT_START/EXIT/CHANGE, CLIENT_START/EXIT).
//  - Stable id: "<client name>:<port name>" + "@usb-<bus path>" for cards on USB (sysfs), so two
//    identical devices differ by the socket; the router falls back to the name when the socket changes.
#include "midi/MidiBackend.h"

#include "platform/Log.h"

#if defined(__linux__) && defined(POLYPI_HAVE_ALSA)

#include <alsa/asoundlib.h>

#include <atomic>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <thread>
#include <unistd.h>

namespace polypi
{
namespace midi
{
namespace
{
const char* kTag = "midi";
constexpr uint32_t kVirtualHandle = 0xFFFF0000u; // never a client:port pair (client <= 255)

uint32_t makeHandle(int client, int port)
{
    return (static_cast<uint32_t>(client) << 8) | static_cast<uint32_t>(port & 0xFF);
}

// "1-1.2" from /sys/class/sound/cardN/device -> .../usb1/1-1/1-1.2/1-1.2:1.0
std::string usbPathOfCard(int card)
{
    if (card < 0)
        return {};
    char link[64];
    std::snprintf(link, sizeof(link), "/sys/class/sound/card%d/device", card);
    char resolved[PATH_MAX];
    if (::realpath(link, resolved) == nullptr)
        return {};
    std::string path = resolved;
    if (path.find("/usb") == std::string::npos)
        return {};
    std::string last = path.substr(path.rfind('/') + 1); // "1-1.2:1.0"
    const size_t colon = last.find(':');
    if (colon != std::string::npos)
        last.resize(colon);
    return last;
}

class AlsaBackend final : public Backend
{
  public:
    explicit AlsaBackend(bool virtualPort) : wantVirtual(virtualPort) {}
    ~AlsaBackend() override { stop(); }

    const char* name() const override { return "alsa"; }

    std::string description() const override
    {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "ALSA sequencer, client %d:%d \"PolyPI\"%s", myClient, myPort,
                      wantVirtual ? " (open to other programs)" : "");
        return buf;
    }

    bool start(Listener& l) override
    {
        if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0)
        {
            PLOG_W(kTag, "ALSA sequencer not available (snd-seq module?): MIDI off");
            seq = nullptr;
            return false;
        }
        snd_seq_set_client_name(seq, "PolyPI");
        myClient = snd_seq_client_id(seq);
        unsigned caps = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_READ;
        if (wantVirtual)
            caps |= SND_SEQ_PORT_CAP_SUBS_WRITE | SND_SEQ_PORT_CAP_SUBS_READ | SND_SEQ_PORT_CAP_DUPLEX;
        myPort = snd_seq_create_simple_port(seq, "PolyPI", caps,
                                            SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        if (myPort < 0)
        {
            PLOG_E(kTag, "cannot create the ALSA port: %s", snd_strerror(myPort));
            snd_seq_close(seq);
            seq = nullptr;
            return false;
        }
        snd_seq_connect_from(seq, myPort, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
        snd_midi_event_new(256, &decoder);
        snd_midi_event_new(16, &encoder);
        snd_midi_event_no_status(decoder, 1); // full status byte on every message
        if (::pipe(wakePipe) != 0)
            wakePipe[0] = wakePipe[1] = -1;
        listener = &l;
        running = true;
        thread = std::thread([this] { inputThread(); });
        PLOG_I(kTag, "ALSA sequencer client %d, port %d", myClient, myPort);
        return true;
    }

    void stop() override
    {
        if (!running.exchange(false))
            return;
        if (wakePipe[1] >= 0)
        {
            const char c = 0;
            (void)!::write(wakePipe[1], &c, 1);
        }
        if (thread.joinable())
            thread.join();
        std::lock_guard<std::mutex> lock(seqMutex);
        if (decoder != nullptr)
            snd_midi_event_free(decoder);
        if (encoder != nullptr)
            snd_midi_event_free(encoder);
        decoder = encoder = nullptr;
        snd_seq_close(seq);
        seq = nullptr;
        for (int& fd : wakePipe)
            if (fd >= 0)
            {
                ::close(fd);
                fd = -1;
            }
    }

    std::vector<PortInfo> ports() override
    {
        std::vector<PortInfo> out;
        std::lock_guard<std::mutex> lock(seqMutex);
        if (seq == nullptr)
            return out;
        if (wantVirtual)
            out.push_back({ kVirtualHandle, "virtual:PolyPI", "PolyPI port (programs)", true, true, true });
        snd_seq_client_info_t* ci;
        snd_seq_port_info_t* pi;
        snd_seq_client_info_alloca(&ci);
        snd_seq_port_info_alloca(&pi);
        snd_seq_client_info_set_client(ci, -1);
        while (snd_seq_query_next_client(seq, ci) >= 0)
        {
            const int client = snd_seq_client_info_get_client(ci);
            const char* clientName = snd_seq_client_info_get_name(ci);
            if (client == SND_SEQ_CLIENT_SYSTEM || client == myClient ||
                std::strncmp(clientName, "Midi Through", 12) == 0)
                continue;
            const int card = snd_seq_client_info_get_card(ci);
            const std::string usb = usbPathOfCard(card);
            snd_seq_port_info_set_client(pi, client);
            snd_seq_port_info_set_port(pi, -1);
            while (snd_seq_query_next_port(seq, pi) >= 0)
            {
                const unsigned caps = snd_seq_port_info_get_capability(pi);
                if (caps & SND_SEQ_PORT_CAP_NO_EXPORT)
                    continue;
                const bool in = (caps & SND_SEQ_PORT_CAP_READ) && (caps & SND_SEQ_PORT_CAP_SUBS_READ);
                const bool outp = (caps & SND_SEQ_PORT_CAP_WRITE) && (caps & SND_SEQ_PORT_CAP_SUBS_WRITE);
                if (!in && !outp)
                    continue;
                const int port = snd_seq_port_info_get_port(pi);
                const std::string portName = snd_seq_port_info_get_name(pi);
                PortInfo info;
                info.handle = makeHandle(client, port);
                info.id = std::string(clientName) + ":" + portName + (usb.empty() ? "" : "@usb-" + usb);
                // "KeyStep 32 MIDI 1" already says the client; otherwise "client - port".
                info.name = portName.rfind(clientName, 0) == 0 ? portName : std::string(clientName) + " - " + portName;
                info.input = in;
                info.output = outp;
                out.push_back(std::move(info));
            }
        }
        return out;
    }

    void setListening(uint32_t handle, bool on) override
    {
        if (handle == kVirtualHandle)
            return; // programs connect to us themselves
        std::lock_guard<std::mutex> lock(seqMutex);
        if (seq == nullptr)
            return;
        const int client = static_cast<int>(handle >> 8), port = static_cast<int>(handle & 0xFF);
        const int err = on ? snd_seq_connect_from(seq, myPort, client, port) : snd_seq_disconnect_from(seq, myPort, client, port);
        if (err < 0 && err != -EBUSY && !(err == -ENOENT && !on))
            PLOG_W(kTag, "%s %d:%d: %s", on ? "connect from" : "disconnect from", client, port, snd_strerror(err));
    }

    bool send(uint32_t handle, const uint8_t* msg, size_t len) override
    {
        std::lock_guard<std::mutex> lock(seqMutex);
        if (seq == nullptr || encoder == nullptr)
            return false;
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_midi_event_reset_encode(encoder);
        if (snd_midi_event_encode(encoder, msg, static_cast<long>(len), &ev) <= 0 || ev.type == SND_SEQ_EVENT_NONE)
            return false;
        snd_seq_ev_set_source(&ev, myPort);
        if (handle == kVirtualHandle)
            snd_seq_ev_set_subs(&ev);
        else
            snd_seq_ev_set_dest(&ev, static_cast<int>(handle >> 8), static_cast<int>(handle & 0xFF));
        snd_seq_ev_set_direct(&ev);
        const int err = snd_seq_event_output_direct(seq, &ev);
        if (err < 0 && err != -EAGAIN)
        {
            if (++sendErrors <= 5)
                PLOG_W(kTag, "send to %u:%u: %s", handle >> 8, handle & 0xFF, snd_strerror(err));
            return false;
        }
        return err >= 0;
    }

  private:
    void inputThread()
    {
        std::vector<pollfd> fds;
        {
            std::lock_guard<std::mutex> lock(seqMutex);
            const int n = snd_seq_poll_descriptors_count(seq, POLLIN);
            fds.resize(static_cast<size_t>(n) + 1);
            snd_seq_poll_descriptors(seq, fds.data(), static_cast<unsigned>(n), POLLIN);
        }
        fds.back() = { wakePipe[0], POLLIN, 0 };
        while (running.load())
        {
            if (::poll(fds.data(), fds.size(), 500) < 0 && errno != EINTR)
                break;
            if (!running.load())
                break;
            drain();
        }
    }

    void drain()
    {
        for (;;)
        {
            uint8_t bytes[16];
            long n = 0;
            uint32_t from = 0;
            bool changed = false;
            {
                std::lock_guard<std::mutex> lock(seqMutex);
                snd_seq_event_t* ev = nullptr;
                const int r = snd_seq_event_input(seq, &ev);
                if (r == -EAGAIN || r == -ENOSPC || ev == nullptr)
                {
                    if (r == -ENOSPC)
                        PLOG_W(kTag, "input overrun");
                    if (r == -ENOSPC)
                        continue;
                    return;
                }
                if (r < 0)
                    return;
                switch (ev->type)
                {
                case SND_SEQ_EVENT_PORT_START:
                case SND_SEQ_EVENT_PORT_EXIT:
                case SND_SEQ_EVENT_PORT_CHANGE:
                case SND_SEQ_EVENT_CLIENT_START:
                case SND_SEQ_EVENT_CLIENT_EXIT:
                case SND_SEQ_EVENT_CLIENT_CHANGE:
                    changed = true;
                    break;
                case SND_SEQ_EVENT_PORT_SUBSCRIBED:
                case SND_SEQ_EVENT_PORT_UNSUBSCRIBED:
                case SND_SEQ_EVENT_SYSEX:
                    break;
                default:
                    snd_midi_event_reset_decode(decoder);
                    n = snd_midi_event_decode(decoder, bytes, sizeof(bytes), ev);
                    from = makeHandle(ev->source.client, ev->source.port);
                    break;
                }
            }
            if (changed)
                listener->portsChanged();
            else if (n > 0)
                listener->received(from, bytes, static_cast<size_t>(n));
        }
    }

    bool wantVirtual;
    snd_seq_t* seq = nullptr;
    snd_midi_event_t* decoder = nullptr;
    snd_midi_event_t* encoder = nullptr;
    int myClient = -1, myPort = -1;
    int wakePipe[2] = { -1, -1 };
    std::mutex seqMutex;
    std::atomic<bool> running{ false };
    std::thread thread;
    Listener* listener = nullptr;
    int sendErrors = 0;
};
} // namespace

std::unique_ptr<Backend> createAlsaBackend(bool virtualPort)
{
    return std::make_unique<AlsaBackend>(virtualPort);
}

bool alsaAvailable()
{
    return true;
}

} // namespace midi
} // namespace polypi

#else // no ALSA (macOS)

namespace polypi
{
namespace midi
{
std::unique_ptr<Backend> createAlsaBackend(bool)
{
    return nullptr;
}

bool alsaAvailable()
{
    return false;
}
} // namespace midi
} // namespace polypi

#endif
