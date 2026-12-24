// What host/hle and gfx still call of diagnostics that are gone. Delete each with its last caller.
#include "dm.h"
struct dm_flags g_flag;
void dm_prof_add(int id, uint64_t ns, uint64_t bytes) { (void)id; (void)ns; (void)bytes; }
void wp_thread_start(void) {}
void dm_watch_load(uint64_t addr, uint64_t len) { (void)addr; (void)len; }
void dm_shot_written(const char *path, int ok) { (void)path; (void)ok; }
int dm_mem_low(void) { return 0; }
