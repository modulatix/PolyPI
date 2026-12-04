#include "Chip.h"

#include <string.h>

#include <algorithm>
#include <chrono>
#include <thread>

namespace ft81x
{
namespace
{
// Bitmap rows may run past the end of the address space by a stride.
constexpr size_t kSpacePadding = 8192;
} // namespace

Chip::Chip()
    : memory(kSpaceSize + kSpacePadding),
      frame(kWidth * kHeight),
      painter(memory.data(), registers)
{
    reset();
}

Chip::~Chip() = default;

void Chip::reset()
{
    std::fill(memory.begin(), memory.end(), 0);
    buildRom(memory.data());
    memset(lists, 0, sizeof(lists));
    back = 0;
    memset(registers, 0, sizeof(registers));
    memset(cmd, 0, sizeof(cmd));
    std::fill(frame.begin(), frame.end(), 0xFF000000);
    setReg(reg::kId, 0x7C);
    setReg(reg::kFrequency, 60000000);
    setReg(reg::kHSize, kWidth);
    setReg(reg::kVSize, kHeight);
    setReg(reg::kPwmHz, 250);
    setReg(reg::kPwmDuty, 128);
    setReg(reg::kCmdbSpace, kRamCmdSize - 4);
    painter.resetHandles();
    for (int font = 16; font < 32; font++)
    {
        romFontHandle(memory.data(), font, painter.handle(font));
    }
    if (copro)
    {
        copro->reset();
    }
    else
    {
        copro = std::make_unique<Coprocessor>(*this);
    }
    frameNumber++;
}

void Chip::write(uint32_t address, const uint8_t* data, size_t size)
{
    if (address == reg::kCmdbWrite)
    {
        writeCommandBulk(data, size);
        return;
    }
    if (address >= kRamCmd && address < kRamCmd + kRamCmdSize)
    {
        for (size_t i = 0; i < size; i++)
        {
            cmd[(address - kRamCmd + i) & (kRamCmdSize - 1)] = data[i];
        }
        return;
    }
    if (address >= kRamReg && address < kRamReg + sizeof(registers))
    {
        uint8_t* bytes = (uint8_t*)registers;
        const uint32_t first = (address - kRamReg) & ~3u;
        const size_t n = std::min<size_t>(size, sizeof(registers) - (address - kRamReg));
        memcpy(bytes + (address - kRamReg), data, n);
        for (uint32_t at = first; at < address - kRamReg + n; at += 4)
        {
            writeRegister(kRamReg + at, registers[at >> 2]);
        }
        return;
    }
    if (address >= kRamDl && address < kRamDl + kRamDlSize)
    {
        const size_t n = std::min<size_t>(size, kRamDl + kRamDlSize - address);
        memcpy((uint8_t*)lists[back] + (address - kRamDl), data, n);
        return;
    }
    if (address < kRamGSize)
    {
        const size_t n = std::min<size_t>(size, kRamGSize - address);
        memcpy(memory.data() + address, data, n);
    }
    // ROM and unmapped space ignore writes.
}

void Chip::read(uint32_t address, uint8_t* data, size_t size)
{
    for (size_t i = 0; i < size; i++)
    {
        const uint32_t a = address + (uint32_t)i;
        uint8_t value = 0;
        if (a < kRamDl)
        {
            value = memory[a];
        }
        else if (a < kRamDl + kRamDlSize)
        {
            value = ((const uint8_t*)lists[back])[a - kRamDl];
        }
        else if (a >= kRamReg && a < kRamReg + sizeof(registers))
        {
            if ((a & ~3u) == reg::kFrames)
            {
                setReg(reg::kFrames, stats.swaps);
            }
            else if ((a & ~3u) == reg::kClock)
            {
                setReg(reg::kClock,
                       (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                           .count() *
                         60);
            }
            value = ((const uint8_t*)registers)[a - kRamReg];
        }
        else if (a >= kRamCmd && a < kRamCmd + kRamCmdSize)
        {
            value = cmd[a - kRamCmd];
        }
        data[i] = value;
    }
}

void Chip::writeRegister(uint32_t address, uint32_t value)
{
    switch (address)
    {
        case reg::kCmdWrite:
            setReg(reg::kCmdWrite, value & (kRamCmdSize - 1));
            copro->run();
            break;
        case reg::kDlSwap:
            if (value & 3)
            {
                swap();
            }
            setReg(reg::kDlSwap, 0);
            break;
        case reg::kCpuReset:
            if (value & 1)
            {
                setReg(reg::kCmdRead, 0);
                setReg(reg::kCmdWrite, 0);
                setReg(reg::kCmdDl, 0);
                copro->reset();
            }
            setReg(reg::kCpuReset, 0);
            break;
        case reg::kId: setReg(reg::kId, 0x7C); break;
        case reg::kHSize: setReg(reg::kHSize, kWidth); break;
        case reg::kVSize: setReg(reg::kVSize, kHeight); break;
        default: break;
    }
}

void Chip::writeCommandBulk(const uint8_t* data, size_t size)
{
    uint32_t write = reg(reg::kCmdWrite);
    for (size_t i = 0; i < size; i++)
    {
        cmd[write] = data[i];
        write = (write + 1) & (kRamCmdSize - 1);
        if ((write & 3) == 0)
        {
            setReg(reg::kCmdWrite, write);
            copro->run();
        }
    }
    setReg(reg::kCmdbSpace, (kRamCmdSize - 4 - ((reg(reg::kCmdWrite) - reg(reg::kCmdRead)) & 4095)) & ~3u);
}

void Chip::swap()
{
    back ^= 1;
    stats.swaps++;
    render();
}

void Chip::render()
{
    const auto start = std::chrono::steady_clock::now();
    if (helpers.empty())
    {
        painter.run(frontList(), kDlWords, frame.data());
    }
    else
    {
        // Horizontal bands, one per thread. Each renderer runs the whole
        // list on a copy of the bitmap handles; the list leaves them all in
        // the same state, so the copies are not merged back.
        const int bands = (int)helpers.size() + 1;
        std::vector<std::thread> threads;
        threads.reserve(helpers.size());
        for (int i = 1; i < bands; i++)
        {
            Renderer* r = helpers[i - 1].get();
            r->copyHandles(painter);
            const int y0 = kHeight * i / bands;
            const int y1 = kHeight * (i + 1) / bands;
            threads.emplace_back([this, r, y0, y1] { r->runBand(frontList(), kDlWords, frame.data(), y0, y1); });
        }
        painter.runBand(frontList(), kDlWords, frame.data(), 0, kHeight / bands);
        for (std::thread& t : threads)
        {
            t.join();
        }
    }
    stats.lastRenderMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    stats.totalRenderMs += stats.lastRenderMs;
    stats.maxRenderMs = std::max(stats.maxRenderMs, stats.lastRenderMs);
    stats.renders++;
    frameNumber++;
}

void Chip::setRenderThreads(int count)
{
    count = std::clamp(count, 1, 8);
    helpers.clear();
    for (int i = 1; i < count; i++)
    {
        helpers.push_back(std::make_unique<Renderer>(memory.data(), registers));
    }
}

void Chip::renderList(const uint32_t* words, uint32_t count, uint32_t* out)
{
    painter.run(words, count, out);
}

// ---------------------------------------------------------------------------

Emulator::Emulator() : chip(std::make_unique<Chip>()) {}
Emulator::~Emulator() = default;

void Emulator::reset()
{
    chip->reset();
}

void Emulator::write(uint32_t address, const void* data, size_t size)
{
    chip->write(address, (const uint8_t*)data, size);
}

void Emulator::read(uint32_t address, void* data, size_t size)
{
    chip->read(address, (uint8_t*)data, size);
}

void Emulator::write8(uint32_t address, uint8_t value)
{
    chip->write(address, &value, 1);
}

void Emulator::write16(uint32_t address, uint16_t value)
{
    const uint8_t bytes[2] = { (uint8_t)value, (uint8_t)(value >> 8) };
    chip->write(address, bytes, 2);
}

void Emulator::write32(uint32_t address, uint32_t value)
{
    const uint8_t bytes[4] = { (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24) };
    chip->write(address, bytes, 4);
}

uint8_t Emulator::read8(uint32_t address)
{
    uint8_t v;
    chip->read(address, &v, 1);
    return v;
}

uint16_t Emulator::read16(uint32_t address)
{
    uint8_t b[2];
    chip->read(address, b, 2);
    return (uint16_t)(b[0] | (b[1] << 8));
}

uint32_t Emulator::read32(uint32_t address)
{
    uint8_t b[4];
    chip->read(address, b, 4);
    return b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24);
}

const uint32_t* Emulator::framebuffer() const
{
    return chip->framebuffer();
}

uint32_t Emulator::frameNumber() const
{
    return chip->frameNumber;
}

uint8_t Emulator::brightness()
{
    return (uint8_t)chip->reg(reg::kPwmDuty);
}

uint8_t Emulator::rotation()
{
    return (uint8_t)chip->reg(reg::kRotate);
}

void Emulator::setRenderThreads(int count)
{
    chip->setRenderThreads(count);
}

void Emulator::render()
{
    chip->render();
}

void Emulator::renderList(const uint32_t* words, uint32_t count, uint32_t* out)
{
    chip->renderList(words, count, out);
}

const Stats& Emulator::stats() const
{
    return chip->stats;
}
} // namespace ft81x
