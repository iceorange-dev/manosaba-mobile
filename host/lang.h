// The game's language for a device's language tag ("zh-Hant-TW", "zh_HK"): it has Simplified and Traditional Chinese. The script decides, then the
// region ("zh-Hans-HK" is Simplified); NULL for any other language, which leaves the profile's own.
#pragma once
#include <string.h>
#include <strings.h>
static inline const char *dm_lang_pick(const char *tag, const char *languages) {
    (void)languages;
    static const char *const chinese[] = {"zh", "cmn", "wuu", "hak", "nan"}, *const traditional[] = {"Hant", "TW", "HK", "MO"};
    size_t n = tag ? strcspn(tag, "-_") : 0;
    if (n == 3 && !strncasecmp(tag, "yue", 3)) return "zh-Hant";
    for (size_t i = 0; i < sizeof chinese / sizeof *chinese; i++) {
        if (n != strlen(chinese[i]) || strncasecmp(tag, chinese[i], n)) continue;
        if (strcasestr(tag + n, "Hans")) return "zh-Hans";
        for (size_t k = 0; k < sizeof traditional / sizeof *traditional; k++) if (strcasestr(tag + n, traditional[k])) return "zh-Hant";
        return "zh-Hans";
    }
    return NULL;
}
