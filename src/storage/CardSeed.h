// Fills a card directory with the stock card content (the firmware's sd-card/: System/ fonts, themes,
// texts, synth patches...) — what scripts/fill_sd.sh does, for a program that carries that content with
// it: the macOS app keeps it in Contents/Resources/sd-card, the Debian package in /usr/share/polypi/sd-card.
#pragma once

#include <string>

namespace polypi
{
// Copies every file of `from` into `card`, keeping the relative paths, when it is missing there or
// differs in size or modification time (like rsync -rt). Never deletes anything; the user's own
// files elsewhere on the card are not touched. Returns how many files were written, -1 on an error
// (logged). Placeholders (.gitkeep) and host metadata (.DS_Store) are skipped.
int seedCard(const std::string& from, const std::string& card);

// Where the stock card content lies for a program in `programDir` (SDL_GetBasePath(): the directory of
// the running binary, symlinks resolved), the first existing of:
//   <programDir>/sd-card                   the macOS app (Contents/Resources) and a plain folder
//   <programDir>/../../share/polypi/sd-card the Debian package: /usr/lib/polypi/polypi
//   <programDir>/../share/polypi/sd-card    a bin/ next to share/ (/usr/bin, /usr/local/bin, a prefix)
// Empty when none exists (a build tree, ~/polypi from scripts/deploy_pi.sh): nothing to seed.
std::string stockCardDir(const std::string& programDir);
} // namespace polypi
