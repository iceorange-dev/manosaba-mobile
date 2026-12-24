// This game's settings for the graphics layer: it clears every depth target at the start of each pass and never samples one, so they take no memory;
// the cross-submission validity ledger saves it nothing.
#include <stdlib.h>
__attribute__((constructor)) static void defaults(void) { setenv("DM_NVN_DS_MEMORYLESS", "1", 0); setenv("DM_NVN_XV", "0", 0); }
