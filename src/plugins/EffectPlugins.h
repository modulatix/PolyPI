// Sample Editor effects from plugin files on the card: what patch 0008 calls in the firmware's PtfxLoader and in
// the "Load Effect..." browser.
#pragma once

#include "Platform.h"
#include "tracker_plugin.h"

namespace polypi
{

// What the browser of /System/Effects lists: the effects built for this platform (".armhf.effect").
const char* effectFileFilter();

// PtfxLoader::readHeader: the 472-byte header a .ptfx of the same effect has, for the browser's names and
// descriptions. False (logged) for a file that cannot be used.
bool readEffectHeader(FileSystem& card, const char* path, PtfxHeader& out);

// PtfxLoader::loadPlugin: loads the module, puts the texts of its list and text parameters into codeBuffer (the UI
// reads them there) and returns its functions. They stay valid until the next effect is loaded; if this one cannot
// be (false, logged), the one before stays.
bool loadEffect(FileSystem& card, const char* path, uint8_t* codeBuffer, uint32_t codeBufferSize, PtfxHeader& outHeader,
                PtfxInitFunc& outInit, PtfxSetParamFunc& outSetParam, PtfxProcessBlockFunc& outProcessBlock);

} // namespace polypi
