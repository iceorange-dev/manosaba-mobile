// compat/sha256.c against FIPS 180-4's vectors, and against itself fed in uneven pieces
#include "CommonCrypto/CommonDigest.h"
#include "check.h"
#include <string.h>
static char g_hex[65];
static const char *sum(const char *p, size_t len, size_t step) {
    CC_SHA256_CTX c; unsigned char d[32]; CC_SHA256_Init(&c);
    for (size_t at = 0, k; at < len; at += k, step = step * 3 % 997 + 1) { k = step < len - at ? step : len - at; CC_SHA256_Update(&c, p + at, (CC_LONG)k); }
    CC_SHA256_Final(d, &c); for (int i = 0; i < 32; i++) snprintf(g_hex + 2 * i, 3, "%02x", d[i]);
    return g_hex;
}
int main(void) {
    static const struct { const char *text, *digest; } known[] = {
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"}, {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"}};
    for (size_t i = 0; i < sizeof known / sizeof *known; i++)
        CHECK(!strcmp(sum(known[i].text, strlen(known[i].text), 1000), known[i].digest), "\"%s\"", known[i].text);
    static char a[1000000]; memset(a, 'a', sizeof a); const char *million = "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";
    CHECK(!strcmp(sum(a, sizeof a, sizeof a), million), "a million 'a's"); CHECK(!strcmp(sum(a, sizeof a, 1), million), "the same in pieces of 1 to 997 bytes");
    return done();
}
