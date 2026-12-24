// gfx/nvn/hle/programs.inc, part of hle_nvn.c (included there in order, one translation unit): Programs
// ---------- Programs ----------
NVN(nvnProgramInitialize, NVNboolean, NVNprogram *p, NVNdevice *d) {
    (void)d; memset(p, 0, sizeof(prog_t)); ((prog_t *)p)->magic = MAGIC('P', 'R', 'O', 'G'); return 1;
}
NVN(nvnProgramFinalize, void, NVNprogram *p) { mtl_prog_release((prog_t *)p); ((prog_t *)p)->magic = 0; }
// Shader key = the first 8 bytes of sha256(the 0x880-byte control section + the code area), the code area being the length at control +0x704 read
// from data. The replay layer looks libraries up by it (16 hex digits); the offline tools name captures by it (shmap_from_capture.py, dmsh_build.py,
// engines/unity/shader_extract.py). The control section alone does not identify a shader: it holds sizes and resource counts but no hash of the
// code. Tears of the Kingdom showed 488 more code areas than its 2704 control sections in the first minute from boot, among them its bloom
// upsampling shader (sample × c[3][0x60]) behind the same control section as one that adds c[3][0x20]; the build kept whichever was captured
// first, so the bloom added a matrix row of an earlier pass and the title picture turned red. Same definition as nxnative's keys_hash (seedds, MIT).
#include <CommonCrypto/CommonDigest.h>
// The control section's own length (plan item 64l; the GPU code versions of bayonetta3-mobile's nvn_control.h, MIT, as data): magic 0x98761234,
// version 1.12 0x838 bytes, 1.14 0x848, 1.15 0x850, 1.16 0x880, the length at +0x20 (both games: every capture 1.16, 0x880). Reading 0x880 of a
// shorter one hashed and dumped whatever followed it (and could run off its mapping); now those bytes are zeros, so keys and .ctl files keep the
// 0x880 bytes the offline tools read, and a 1.16 key is unchanged. Another version: reported once, read as 0x880 as before
static uint32_t ctl_len(const void *control) {
    const uint8_t *p = control; uint32_t magic, major, minor, size;
    memcpy(&magic, p, 4); memcpy(&major, p + 4, 4); memcpy(&minor, p + 8, 4); memcpy(&size, p + 0x20, 4);
    if (magic == 0x98761234u && major == 1 && ((minor == 12 && size == 0x838) || (minor == 14 && size == 0x848) || (minor == 15 && size == 0x850))) return size;
    if (!(magic == 0x98761234u && major == 1 && minor == 16 && size == 0x880)) { static _Atomic int said; if (!atomic_exchange(&said, 1)) LOG("[nvn] [red] shader control section version %u.%u, length %#x (magic %#x): not known, read as 0x880 bytes", major, minor, size, magic); }
    return 0x880;
}
static const uint8_t *ctl_880(const void *control, uint8_t buf[0x880]) {   // the control section as 0x880 bytes, zeros past its own length
    uint32_t n = ctl_len(control); if (n >= 0x880) return control;
    memcpy(buf, control, n); memset(buf + n, 0, 0x880 - n); return buf;
}
static void shader_key(const NVNshaderData *sd, uint8_t key[8]) {
    uint32_t len = *(const uint32_t *)((const uint8_t *)sd->control + 0x704);
    uint8_t md[CC_SHA256_DIGEST_LENGTH], cb[0x880]; CC_SHA256_CTX h; CC_SHA256_Init(&h);
    CC_SHA256_Update(&h, ctl_880(sd->control, cb), 0x880);
    if (sd->data && len && len < (1u << 24)) CC_SHA256_Update(&h, (const void *)(uintptr_t)sd->data, len);
    CC_SHA256_Final(md, &h); memcpy(key, md, 8);
}
// The functional key (mtl_prog_fkeys, plan item 169; Touchable's internal/tools/shader_keys.py, MIT, written anew): control +0x700 the constants' start,
// +0x704 the end of the code area, +0x708 its start, +0x714 the stage (0 vertex, 1 pixel, 5 compute), +0x748 a compute shader's workgroup; the hash of
// {stage, constants' start - start, end - constants' start, workgroup x y z} as six u32 and the bytes from start to end. Shaders the game ships twice
// with other metadata in the control section get one functional key (manosaba's capture: 2,740 shaders, 1,299 functional keys)
static void shader_fkey(const NVNshaderData *sd, uint8_t out[8]) {
    memset(out, 0, 8);
    const uint8_t *c = (const uint8_t *)sd->control; if (!c || !sd->data) return;
    uint32_t cst, end, start, stage, local[3] = {0, 0, 0}; memcpy(&cst, c + 0x700, 4); memcpy(&end, c + 0x704, 4); memcpy(&start, c + 0x708, 4); memcpy(&stage, c + 0x714, 4);
    if ((stage != 0 && stage != 1 && stage != 5) || start >= cst || cst > end || end >= (1u << 24)) return;
    if (stage == 5) memcpy(local, c + 0x748, 12);
    uint32_t hdr[6] = {stage, cst - start, end - cst, local[0], local[1], local[2]};
    uint8_t md[CC_SHA256_DIGEST_LENGTH]; CC_SHA256_CTX h; CC_SHA256_Init(&h);
    CC_SHA256_Update(&h, hdr, sizeof hdr); CC_SHA256_Update(&h, (const uint8_t *)(uintptr_t)sd->data + start, end - start);
    CC_SHA256_Final(md, &h); memcpy(out, md, 8);
}
// Shader stage: a graphics code area starts with the 78563412 marker + 0x30 header, then the first SPH word has type bits 0–4 (1 = VTG, 2 = pixel) and shader type bits 10–13 (1 = vertex, 5 = pixel);
// no marker = compute (data is bare instructions). Same test as the offline shmap_from_capture.py / dmsh_build.py. Needed when BindProgram attaches a program per stage bit (see nvn_mtl.m prog_bind)
static uint8_t shader_stage(const NVNshaderData *sd) {
    const uint8_t *d = (const uint8_t *)sd->data; if (!d) return 0xff;
    if (*(const uint32_t *)d != 0x12345678u) return 5;
    uint32_t w0 = *(const uint32_t *)(d + 0x30);
    if ((w0 & 0x1f) == 1 && ((w0 >> 10) & 0xf) == 1) return 0;
    if ((w0 & 0x1f) == 2 && ((w0 >> 10) & 0xf) == 5) return 1;
    static int red; if (!red++) LOG("[red] ProgramSetShaders: SPH first word %#x is not vertex / pixel (tessellation / geometry shaders not supported)", w0);
    return 0xff;
}
NVN(nvnProgramSetShaders, NVNboolean, NVNprogram *p, int n, const NVNshaderData *sd) {
    prog_t *o = (prog_t *)p;
    if (n < 0 || n > 6) { LOG("[red] ProgramSetShaders: stage count %d", n); return 0; }
    mtl_prog_release(o); o->nstage = n; o->serial = nvn_new_serial();
    uint8_t fk[6][8] = {{0}};
    for (int i = 0; i < n; i++) { shader_key(&sd[i], o->key[i]); shader_fkey(&sd[i], fk[i]); o->kstage[i] = shader_stage(&sd[i]); }
    mtl_prog_fkeys(o->serial, fk);
    return 1;
}

