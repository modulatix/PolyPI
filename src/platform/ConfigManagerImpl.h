// The firmware's persistent config (strMtConfig; EEPROM/flash on the device, a file on the SD card
// on i.MX) as a plain file: <state_dir>/config.bin, default ~/.polypi/config.bin. Byte layout is the
// device's, so the file can be swapped with a hardware Tracker+.
#pragma once

#include "ConfigManager.h"

#include <string>

class ConfigManagerImpl final : public ConfigManager
{
  public:
    void init(const std::string& filePath);
    const std::string& path() const { return filePath; }

    // False if the file does not exist or is shorter than address + size (fresh start: the firmware
    // then uses its defaults).
    bool readData(int address, void* data, int size) override;
    void writeData(int address, void* data, int size) override;

  private:
    std::string filePath;
};
