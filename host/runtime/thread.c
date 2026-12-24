// What a guest thread finds in its thread slots: the host's gate, no x18, its TLS block, and its ThreadLocalRegion, whose word at 0x1f8 is the
// current thread object.
#include "dm.h"
enum { TLS_SIZE = 8192, TLR_SIZE = 0x200, THREAD_OBJECT_SIZE = 0x400 };
extern void dm_gate(void);
typedef struct { void *tls, *tlr; } blocks;   // freed when the thread exits: the guest overwrites the slots, so they are kept here
static pthread_key_t g_blocks; static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static void blocks_free(void *p) { blocks *b = p; free(b->tls); free(b->tlr); free(b); }
static void blocks_key(void) { if (pthread_key_create(&g_blocks, blocks_free)) die("cannot create the thread blocks' key"); }
void guest_thread_init(void) {
    blocks *b = calloc(1, sizeof *b); *b = (blocks){calloc(1, TLS_SIZE), calloc(1, TLR_SIZE + THREAD_OBJECT_SIZE)};
    *(void **)((uint8_t *)b->tlr + 0x1f8) = (uint8_t *)b->tlr + TLR_SIZE;
    pthread_once(&g_once, blocks_key); pthread_setspecific(g_blocks, b);
    dm_slot_set(g_keygate, (void *)dm_gate); dm_slot_set(g_key18, 0); dm_slot_set(g_keytls, b->tls); dm_slot_set(g_keytlr, b->tlr);
}
