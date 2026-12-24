// The player's settings: files/settings.txt, which the settings panel writes (Shell.java), under env.txt in the external folder (development)
#pragma once
#include <stdbool.h>
typedef struct { int fps; bool cool_when_hot, perf_line; } player_settings;   // those that take effect during play; cool_when_hot: 30 fps then
// Both files into the environment, before dm_cfg() reads it; the render height "native" becomes the 16:9 picture of a screen of w x h pixels
void settings_boot(const char *settings, const char *env, unsigned w, unsigned h);
player_settings settings_now(void);   // from the files as they are
