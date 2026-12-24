// The host's settings: read once from the environment (the command line's, what an app sets, its env.txt) into one typed value. Nothing else in the
// host reads the environment: a value nobody sets is a constant, not a switch.
#pragma once
#include <stdbool.h>

typedef enum { DM_SOUND_SILENT, DM_SOUND_MUTED, DM_SOUND_ON } dm_sound;   // a sink that plays nothing | the sound card, fed silence | playing
typedef enum { DM_FPS_30 = 30, DM_FPS_60 = 60 } dm_fps;

typedef struct {
    // Folders and files; the first five default to the profile's workspace under DM_ROOT
    const char *romfs, *sysfont;               // DM_ROMFS, DM_SYSFONT
    const char *shader_map, *shaders;          // DM_NVN_SHMAP; DM_MSL_DIR (Metal libraries) or DM_VK_SHADERS (Vulkan bundle)
    const char *save, *temp, *cache;           // DM_SAVE, DM_TEMP, DM_CACHE
    const char *pipeline_cache;                // DM_VK_PCACHE; NULL: none kept
    // The player's choices
    const char *language;                      // DM_LANG
    dm_sound sound;                            // DM_AUDIO=0|1, DM_AUDIO_MUTE=1
    dm_fps fps;                                // DM_FPS
    unsigned render_lines;                     // DM_RENDER_HEIGHT; 0: the game's own
    unsigned display_w, display_h;             // DM_DISPLAY_SIZE=<w>x<h>
    bool upscale, perf_line, window;           // DM_UPSCALE=metalfx, DM_PERF_LINE=1, DM_WINDOW=1
    // Test drive
    const char *keys, *commands, *shots;       // DM_KEYS, DM_CMD, DM_NVN_SHOT; NULL: none
    unsigned watch_s;                          // DM_WATCH: end the run after this many seconds; 0: never
} dm_config;

const dm_config *dm_cfg(void);   // read at the first call
