#include "midi/MidiVirtual.h"

#include "midi/MidiTime.h"

namespace polypi
{
namespace midi
{

std::string VirtualMidiBackend::description() const
{
    return "virtual devices (no system MIDI)";
}

bool VirtualMidiBackend::start(Listener& l)
{
    std::lock_guard<std::mutex> lock(mutex);
    listener = &l;
    return true;
}

void VirtualMidiBackend::stop()
{
    std::lock_guard<std::mutex> lock(mutex);
    listener = nullptr;
}

VirtualMidiBackend::Device* VirtualMidiBackend::find(const std::string& id)
{
    for (Device& d : devices)
        if (d.id == id)
            return &d;
    return nullptr;
}

VirtualMidiBackend::Device* VirtualMidiBackend::find(uint32_t handle)
{
    if (handle == 0)
        return nullptr;
    for (Device& d : devices)
        if (d.handle == handle)
            return &d;
    return nullptr;
}

std::vector<PortInfo> VirtualMidiBackend::ports()
{
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<PortInfo> out;
    for (const Device& d : devices)
        if (d.handle != 0)
            out.push_back({ d.handle, d.id, d.name, d.input, d.output });
    return out;
}

void VirtualMidiBackend::setListening(uint32_t handle, bool on)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (Device* d = find(handle))
        d->listening = on && d->input;
}

bool VirtualMidiBackend::send(uint32_t handle, const uint8_t* msg, size_t len)
{
    std::lock_guard<std::mutex> lock(mutex);
    Device* d = find(handle);
    if (d == nullptr || !d->output)
        return false;
    d->sent.push_back({ nowNs(), std::vector<uint8_t>(msg, msg + len) });
    return true;
}

bool VirtualMidiBackend::plug(const std::string& id, const std::string& name, bool input, bool output)
{
    Listener* l = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex);
        Device* d = find(id);
        if (d != nullptr && d->handle != 0)
            return false;
        if (d == nullptr)
        {
            devices.push_back({});
            d = &devices.back();
            d->id = id;
        }
        d->name = name;
        d->input = input;
        d->output = output;
        d->listening = false;
        d->handle = nextHandle++;
        l = listener;
    }
    if (l != nullptr)
        l->portsChanged();
    return true;
}

bool VirtualMidiBackend::unplug(const std::string& id)
{
    Listener* l = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex);
        Device* d = find(id);
        if (d == nullptr || d->handle == 0)
            return false;
        d->handle = 0;
        d->listening = false;
        l = listener;
    }
    if (l != nullptr)
        l->portsChanged();
    return true;
}

bool VirtualMidiBackend::play(const std::string& id, const std::vector<uint8_t>& msg)
{
    Listener* l = nullptr;
    uint32_t handle = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        Device* d = find(id);
        if (d == nullptr || d->handle == 0 || !d->listening || msg.empty())
            return false;
        handle = d->handle;
        l = listener;
    }
    if (l != nullptr)
        l->received(handle, msg.data(), msg.size());
    return l != nullptr;
}

bool VirtualMidiBackend::listening(const std::string& id)
{
    std::lock_guard<std::mutex> lock(mutex);
    Device* d = find(id);
    return d != nullptr && d->handle != 0 && d->listening;
}

std::vector<VirtualMidiBackend::Sent> VirtualMidiBackend::takeSent(const std::string& id)
{
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<Sent> out;
    if (Device* d = find(id))
        out.swap(d->sent);
    return out;
}

} // namespace midi
} // namespace polypi
