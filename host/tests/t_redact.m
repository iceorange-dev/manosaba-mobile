#include "../../ios/Sources/redact.h"
#include "check.h"
#define ID "0A1B2C3D-0000-1111-2222-333344445555"
int main(void) { @autoreleasepool {
    static NSString *const lines[][2] = {
        {@"RomFS /private/var/mobile/Containers/Data/Application/" ID "/Documents/RomFS", @"RomFS <app data>/Documents/RomFS"},
        {@"/var/containers/Bundle/Application/" ID "/DmIOS.app", @"<app bundle>/DmIOS.app"},
        {@"open \"/Users/someone/dm-work\" /Users/Shared/x", @"open \"/Users/<user>/dm-work\" /Users/Shared/x"},
        {@"session " ID ", radio 0a:1b:2c:3d:4e:5f", @"session <uuid>, radio <mac>"},
        {@"from 192.168.1.20: some.one+tag@mail.example.com", @"from <ip>: <email>"},
        {@"version 2.0.4 at 03:04:05.678Z, 300.1.2.3, a 1.2.3.4.5 b, sdk+0x14fbe0, name@",
            @"version 2.0.4 at 03:04:05.678Z, 300.1.2.3, a 1.2.3.4.5 b, sdk+0x14fbe0, name@"}};
    for (size_t i = 0; i < sizeof lines / sizeof *lines; i++)
        CHECK([dm_redacted(lines[i][0]) isEqualToString:lines[i][1]], "%s", dm_redacted(lines[i][0]).UTF8String);
    return checked();
} }
