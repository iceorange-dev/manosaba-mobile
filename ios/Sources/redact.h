// A log made fit to share: without the app's folder names, user names, UUIDs, MAC and IPv4 addresses, and e-mail addresses.
#pragma once
#import <Foundation/Foundation.h>
static inline NSString *dm_redacted(NSString *text) {
    static NSString *const rules[][2] = {
        {@"(/private)?/var/mobile/Containers/Data/Application/[0-9A-Fa-f-]{36}", @"<app data>"},
        {@"(/private)?/var/containers/Bundle/Application/[0-9A-Fa-f-]{36}", @"<app bundle>"},
        {@"/Users/(?!Shared\\b)[^/ \"':\\n]+", @"/Users/<user>"},
        {@"\\b[0-9A-Fa-f]{8}(-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}\\b", @"<uuid>"},
        {@"\\b[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}\\b", @"<mac>"},
        {@"(?<![\\w.])(25[0-5]|2[0-4]\\d|1?\\d?\\d)(\\.(25[0-5]|2[0-4]\\d|1?\\d?\\d)){3}(?!\\w|\\.\\d)", @"<ip>"},
        {@"[A-Za-z0-9._+-]+@[A-Za-z0-9-]+(\\.[A-Za-z0-9-]+)*\\.[A-Za-z]{2,}", @"<email>"},
    };
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++)
        text = [text stringByReplacingOccurrencesOfString:rules[i][0] withString:rules[i][1]
            options:NSRegularExpressionSearch range:NSMakeRange(0, text.length)];
    return text;
}
