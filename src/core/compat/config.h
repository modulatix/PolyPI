// PolyPI wrapper around core/config/config.h. src/core/compat is first on the include path, so core code
// that does `#include "config.h"` gets this file, which pulls in the original and then replaces the
// MCU-specific macros.
#pragma once

#include_next "config.h"

// No linker-script memory regions on a hosted OS.
#undef DMAMEM
#undef AUDIO_CORE_FLASH
#undef AUDIO_CORE_RAM
#undef OCRAM_BSS_SECTION
#define DMAMEM
#define AUDIO_CORE_FLASH
#define AUDIO_CORE_RAM
#define OCRAM_BSS_SECTION

// No CPSID/CPSIE: the "audio interrupt" is a thread, so a global critical section is a lock shared
// with the audio thread (src/core/compat/polypi_irq.h, src/core/support/InterruptLock.cpp).
void polypiDisableGlobalInterrupts();
void polypiEnableGlobalInterrupts();
#undef DISABLE_GLOBAL_INTERRUPTS
#undef ENABLE_GLOBAL_INTERRUPTS
#define DISABLE_GLOBAL_INTERRUPTS() polypiDisableGlobalInterrupts()
#define ENABLE_GLOBAL_INTERRUPTS()  polypiEnableGlobalInterrupts()
