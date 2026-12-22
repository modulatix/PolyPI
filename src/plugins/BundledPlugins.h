// The plugins PolyPI comes with (CHIP, OXIDE, the Sample Editor effects): files next to the program, copied to the
// card, where the firmware looks for them, as they are on a Tracker's card.
#pragma once

#include "Platform.h"

#include <string>

namespace polypi
{

// The folder of the running program's own plugin files, the first existing of
//   <program's folder>/plugins                the packages (/usr/lib/polypi/plugins...), ~/polypi of deploy_pi.sh
//   <program's folder>/../Resources/plugins   the macOS app
//   <program's folder>/../plugins             a build tree (build/<preset>/bin and /plugins)
// Empty when there is none.
std::string bundledPluginsDir();

// Copies the plugins in `from` into the card's /System/Synths and /System/Effects: files that are missing there and
// older or damaged copies of our own (the header says BUNDLED = 1). A file of that name that the user built stays.
// Also removes the code-less "<effect>.ptfx" files PolyPI 0.2.0 and earlier put there: a Tracker would run them.
// Runs after every mount of the card. Returns how many files were written.
int installBundledPlugins(FileSystem& card, const std::string& from);

} // namespace polypi
