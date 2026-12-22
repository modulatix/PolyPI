/* What a PolyPI plugin module exports: one constant, polypi_synth or polypi_effect. build_plugin.sh adds the
 * small source file that defines it; the plugin's own sources stay the ones for the hardware (psyn_plugin_entry,
 * or the plugin_* functions of an effect). The program reads the same structures (src/plugins).
 * Files built with a released SDK are out there: these structures do not change while the plugin file's API number
 * stays the same (docs/plugins.md, "The interface"). */
#ifndef POLYPI_PLUGIN_H_
#define POLYPI_PLUGIN_H_

#include <stdint.h>

#define POLYPI_EXPORT __attribute__((visibility("default")))

#if defined(PSYN_MAGIC) /* after psyn/psyn_plugin.h */
typedef struct PolypiSynth
{
    uint32_t hostApiSize;   /* sizeof(PsynHostApi) of the SDK the module was built with */
    uint32_t pluginApiSize; /* sizeof(PsynPluginApi) */
    const PsynPluginApi* (*entry)(const PsynHostApi* host);
} PolypiSynth;
#endif

#if defined(PTFX_MAGIC) /* after tracker_plugin.h */
typedef struct PolypiEffect
{
    uint32_t hostApiSize; /* sizeof(PtfxHostApi) */
    uint32_t paramCount;
    const PluginParam* params; /* PLUGIN_PARAMS */
    PtfxInitFunc init;
    PtfxSetParamFunc setParam;
    PtfxProcessBlockFunc processBlock;
} PolypiEffect;
#endif

#endif
