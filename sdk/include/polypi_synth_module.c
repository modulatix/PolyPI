/* Added to every synth module by build_plugin.sh: the one thing it exports. */
#include <psyn/psyn_plugin.h>

#include "polypi_plugin.h"

POLYPI_EXPORT const PolypiSynth polypi_synth = {sizeof(PsynHostApi), sizeof(PsynPluginApi), psyn_plugin_entry};
