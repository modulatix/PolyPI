/* A synth module as an SDK older than this one would have built it: its function table ends before
 * voice_tick_idle and randomize_patch, and what lies behind it in memory is not a function.
 * polypi_synth_files_test puts it into a plugin file whose header claims these functions, and plays it. */
#include <psyn/psyn_plugin.h>

#include "polypi_plugin.h"

#include <string.h>

static const PsynHostApi* g_host;
static float g_phase, g_level;

static void create_metadata(const void* patch, void* meta)
{
    (void)patch;
    const PsynParamDesc gain = {"Gain", 0.0f, -36.0f, 6.0f, 1, 0, 0, 0, 20, 0, 0};
    const PsynLayoutElement elements[] = {{1, 0, 0}};
    g_host->meta_set_info(meta, 1, true, false, 8);
    g_host->meta_set_param_count(meta, 1);
    g_host->meta_set_param(meta, 0, &gain);
    g_host->meta_add_flat_section(meta, "Voice", "Voice", elements, 1);
}

static void* create_voice(int index)
{
    (void)index;
    return g_host->slot_alloc(16, 8);
}

static void destroy_voice(void* voice)
{
    g_host->slot_free(voice);
}

static void on_midi_event(void* voice, const PsynVoiceContext* context, const PsynMidiEvent* event)
{
    (void)voice;
    (void)context;
    if (event->type == PSYN_MIDI_NOTE_ON || event->type == PSYN_MIDI_NOTE_OFF)
        g_level = event->type == PSYN_MIDI_NOTE_ON && event->data2 > 0 ? 0.2f : 0.0f;
}

static void render_audio(void* voice, const PsynVoiceContext* context, float* left, float* right, float* const* aux, int count)
{
    (void)voice;
    (void)context;
    (void)aux;
    (void)count;
    for (uint32_t i = 0; i < g_host->block_size; ++i)
    {
        g_phase += 0.01f;
        if (g_phase >= 1.0f)
            g_phase -= 1.0f;
        left[i] = right[i] = g_level * (g_phase - 0.5f);
    }
}

static struct
{
    PsynPluginApi api;
} g_table;

static const PsynPluginApi* entry(const PsynHostApi* host)
{
    g_host = host;
    memset(&g_table, 0xA5, sizeof(g_table)); /* what happens to lie behind the table */
    memset(&g_table, 0, offsetof(PsynPluginApi, voice_tick_idle));
    g_table.api.create_metadata = create_metadata;
    g_table.api.create_voice = create_voice;
    g_table.api.destroy_voice = destroy_voice;
    g_table.api.voice_on_midi_event = on_midi_event;
    g_table.api.voice_render_audio = render_audio;
    return &g_table.api;
}

/* The host's table was shorter then, too: offsetof() of a function that came later. */
POLYPI_EXPORT const PolypiSynth polypi_synth = {offsetof(PsynHostApi, read_file), offsetof(PsynPluginApi, voice_tick_idle), entry};
