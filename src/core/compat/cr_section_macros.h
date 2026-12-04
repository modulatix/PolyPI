// PolyPI replacement for core/include/cr_section_macros.h (NXP MCUXpresso placement macros).
// src/core/compat is first on the include path, so every `#include <cr_section_macros.h>` /
// `#include "cr_section_macros.h"` outside core/include lands here. A hosted OS has no MCU memory
// banks: all placement macros expand to nothing and the objects live in ordinary .text/.data/.bss.
#ifndef CR_SECTION_MACROS_H_INCLUDED
#define CR_SECTION_MACROS_H_INCLUDED

#define __SECTION_EXT(type, bank, name)
#define __SECTION(type, bank)
#define __SECTION_SIMPLE(type)

#define __DATA_EXT(bank, name)
#define __DATA(bank)
#define __BSS_EXT(bank, name)
#define __BSS(bank)
#define __AFTER_VECTORS_EXT(name)
#define __AFTER_VECTORS
#define __RAM_FUNC_EXT(name)
#define __RAM_FUNC
#define __RAMFUNC_EXT(bank, name)
#define __RAMFUNC(bank)
#define __NOINIT_DEF
#define __NOINIT_EXT(bank, name)
#define __NOINIT(bank)
#define __RODATA_EXT(bank, name)
#define __RODATA(bank)
#define __TEXT_EXT(bank, name)
#define __TEXT(bank)

#endif // CR_SECTION_MACROS_H_INCLUDED
