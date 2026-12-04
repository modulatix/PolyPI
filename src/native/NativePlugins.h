// PolyPI: native synth engines and Sample Editor effects (NativeSynths.cpp, NativeEffects.cpp).
#pragma once

#include "Platform.h"

namespace polypi
{

// Writes "<card>/System/Effects/<effect>.ptfx" for every linked-in effect whose file is missing or
// different, so the firmware's "Load Effect..." browser finds them. Returns the number of files written.
int installNativeEffectStubs(FileSystem& fs);

} // namespace polypi
