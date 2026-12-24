// The game this host is built for: games/<id>/game.json as C (tools/gen_game.py writes gen/<id>/game_profile.c), and what its own sources add.
#pragma once
#include <stdint.h>

typedef struct { const char *path; long long size; } dm_game_file;
typedef struct {
    const char *id, *title, *version, *engine;
    uint64_t program_id;
    const char *modules, *main_build_id;       // "main sdk subsdk0", in the order their initializers run
    const char *language, *languages;          // the game's own default; all of them, separated by spaces (nn::settings codes)
    int screen_w, screen_h;                    // the console's picture
    unsigned guest_heap_mb;                    // on iOS; the rest of the reserved address space is the alias region
    int nvn_api_major, nvn_api_minor;
    struct { int tex, ntex, samp, nsamp, img, nimg; } nvn_c2;   // the shaders' handle tables: byte offset and slots
    int nvn_depth_mode, present_fifo;
    uint32_t npdm_sysres; uint8_t npdm_prio_hi, npdm_prio_lo;   // from the game's NPDM
    const dm_game_file *romfs_files; int romfs_nfiles;          // key files with their sizes, which also tell the version
    const char *romfs_tree; int romfs_tree_files; long long romfs_tree_bytes;   // the folder all the data is in
    const char *const *save_sync; int save_sync_n;              // the save files iCloud keeps, as globs under the save's root
    const int *aoc; int aoc_n;
    struct { const char *romfs, *sysfont, *product, *shader_map, *msl; } ws;   // under DM_ROOT
} dm_game_profile;
extern const dm_game_profile dm_game;

// games/<id>/graphics.c
void dm_game_boot(void);                               // on the guest's main thread, right before nnMain
void dm_game_native_screen(unsigned w, unsigned h);    // the setting "Native": the window is on a screen of w x h pixels now (any thread)

// hle_fs.c still calls these two; they do nothing (game/game.c)
void dm_game_mount_save(const char *dir);
void dm_game_save_precommit(const char *workdir);
