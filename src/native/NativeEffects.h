// PolyPI: Sample Editor effects (editor-fx-sdk/effects/*.c) linked into the binary.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace polypi::effects
{

// A ".ptfx" file for the card: the same 472-byte PtfxHeader and parameter string table that
// editor-fx-sdk/ptfx_builder.py produces, but no machine code. The firmware's file browser lists it and
// the patched PtfxLoader::loadPlugin (patch 0008) runs the linked-in effect with the same display name.
struct StubFile
{
    std::string fileName; // "<source name>.ptfx"
    std::vector<uint8_t> data;
};

std::vector<StubFile> stubFiles();

// Names (PTFX_NAME) of all linked-in effects, in source file order.
std::vector<std::string> effectNames();

} // namespace polypi::effects
