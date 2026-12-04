/* PolyPI: one Sample Editor effect from editor-fx-sdk/effects, compiled natively (see NativeEffects.cpp). */
#ifndef POLYPI_NATIVE_EFFECT_H_
#define POLYPI_NATIVE_EFFECT_H_

#include "tracker_plugin.h" /* editor-fx-sdk version: PtfxHeader + PluginParam */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PolypiNativeEffect
{
    const char* id;       /* source file name without ".c", also the stub's file name */
    const char* name;     /* PTFX_NAME */
    const char* author;   /* PTFX_AUTHOR */
    uint16_t flags;       /* PTFX_FLAGS as PtfxFlags bits */
    uint32_t scratchSize; /* PTFX_SCRATCH */
    const PluginParam* params;
    uint32_t paramCount;
    PtfxInitFunc init;
    PtfxSetParamFunc setParam;
    PtfxProcessBlockFunc processBlock;
} PolypiNativeEffect;

#ifdef __cplusplus
}
#endif

#endif
