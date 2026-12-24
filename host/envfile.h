// Settings from a text file, for a phone with no command line (the iOS app's dm/env.txt and Documents/env.txt, Android's env.txt and settings.txt):
// NAME=value a line, # comments; only DM_ and MTL_ names, so a stray file cannot change HOME or DYLD_*.
#pragma once
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// Each setting of the file in order through fn; returns how many, -1 without a file
static inline int dm_env_file_each(const char *path, void (*fn)(const char *name, const char *value, void *ctx), void *ctx) {
    FILE *f = fopen(path, "r"); if (!f) return -1;
    char line[1024], name[64]; int n = 0, at;
    while (fgets(line, sizeof line, f)) {
        at = 0;
        if (sscanf(line, " %63[A-Za-z0-9_] = %n", name, &at) != 1 || !at) continue;
        if (strncmp(name, "DM_", 3) && strncmp(name, "MTL_", 4)) continue;
        char *v = line + at, *end = v + strlen(v);
        while (end > v && isspace((unsigned char)end[-1])) *--end = 0;
        fn(name, v, ctx); n++;
    }
    fclose(f); return n;
}
