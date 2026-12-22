/* Added after an effect's source by build_plugin.sh: the one thing the module exports. */
#include "tracker_plugin.h"

#include "polypi_plugin.h"

POLYPI_EXPORT const PolypiEffect polypi_effect = {
    sizeof(PtfxHostApi), sizeof(PLUGIN_PARAMS) / sizeof(PLUGIN_PARAMS[0]), PLUGIN_PARAMS,
    plugin_init, plugin_set_param, plugin_process_block,
};
