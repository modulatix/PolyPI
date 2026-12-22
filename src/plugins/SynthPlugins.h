// Synth engines from plugin files on the card: what patch 0007 puts between the firmware's PsynLoader and
// /System/Synths, and what the tests ask.
#pragma once

#include "PolySynth/FileSystem.h"
#include "PolySynth/psyn_plugin.h"

#include <memory>

namespace polypi
{

// Wraps the card's /System/Synths for PsynLoader (core/synth/Synth.cpp). Every listing reads the plugin files
// again and shows a "<CODE>.psyn" for each usable one: the header the firmware expects, made from the plugin
// file's own, and the file's checksum in place of the code, so a rescan notices a replaced file.
std::unique_ptr<polysynth::FileSystem> makeSynthPluginsFileSystem(std::unique_ptr<polysynth::FileSystem> cardFolder);

// PsynLoader loads an engine's "image": loads the module afresh and calls its entry function. The table of its
// functions is good until unloadSynthPlugin(); nullptr if it cannot be loaded (logged)...
const PsynPluginApi* loadSynthPlugin(const char* codeName, const PsynHostApi* host);
// ...and drops it: no voices left, the image is evicted or the file was replaced.
void unloadSynthPlugin(const char* codeName);

} // namespace polypi
