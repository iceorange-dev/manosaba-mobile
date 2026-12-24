// DM_CMD=<file>: drives a run from outside, a command a line, run in order as lines are appended (the file is made when missing):
//   key <name> [ms]   holds a key for ms, 200 without (A B X Y LS RS L R ZL ZR PLUS MINUS LEFT UP RIGHT DOWN, the left stick LSL LSR LSU LSD)
//   wait <frames>     until so many more frames were presented
//   sleep <ms>
//   shot <path>       the next presented frame as a PNG
//   quit              the orderly exit
#include <fcntl.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <unistd.h>
#include "config.h"
#include "dm.h"
uint32_t hid_key_mask(const char *name);   // hle_hid.c
void hid_cmd_keys(uint64_t down, uint64_t up);

enum { LINE = 1024 };

static void sleep_ms(unsigned ms) { usleep(ms * 1000); }
static void run_command(const char *line) {
    char word[8] = "", key[8] = ""; int at = 0; unsigned n = 0;
    if (sscanf(line, " %7s %n", word, &at) != 1 || *word == '#') return;
    const char *rest = line + at;
    LOG("[cmd] %s", line);
    if (!strcmp(word, "key") && sscanf(rest, "%7s", key) == 1 && hid_key_mask(key)) {
        if (sscanf(rest, "%*s %u", &n) != 1) n = 200;
        hid_cmd_keys(hid_key_mask(key), 0); sleep_ms(n); hid_cmd_keys(0, hid_key_mask(key));
    } else if (!strcmp(word, "wait") && sscanf(rest, "%u", &n) == 1) {
        for (uint64_t until = dm_nvn_frame_count() + n; dm_nvn_frame_count() < until;) sleep_ms(5);
    } else if (!strcmp(word, "sleep") && sscanf(rest, "%u", &n) == 1) sleep_ms(n);
    else if (!strcmp(word, "shot") && *rest) dm_gfx_shot_at(1, rest);
    else if (!strcmp(word, "quit")) dm_host_shutdown("the command channel's quit");
    else LOG("[red] command channel: not a command: %s", line);
}

// A file copied over the old one (a push to a phone) is another file: followed from its start
static bool replaced(const char *path, int fd) { struct stat now, had; return !stat(path, &now) && !fstat(fd, &had) && now.st_ino != had.st_ino; }
static void *follow(void *path) {
    char line[LINE]; size_t n = 0;
    for (int fd = open(path, O_RDONLY | O_CREAT, 0644); fd >= 0;) {
        ssize_t got = read(fd, line + n, 1);
        if (got <= 0) {
            if (replaced(path, fd)) { close(fd); fd = open(path, O_RDONLY); n = 0; }
            sleep_ms(50);
        } else if (line[n] != '\n') { if (n < LINE - 1) n++; }
        else { line[n] = 0; n = 0; run_command(line); }
    }
    LOG("[red] command channel: cannot open %s", (const char *)path);
    return NULL;
}
void dm_cmd_start(void) {
    if (!dm_cfg()->commands) return;
    pthread_t t; if (!pthread_create(&t, NULL, follow, (void *)dm_cfg()->commands)) pthread_detach(t);
}
