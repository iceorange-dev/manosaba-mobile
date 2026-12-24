// Part of hle_nvn.c: textures and their views
NVN(nvnTextureBuilderSetDefaults, void, NVNtextureBuilder *b) {
    *(tex_builder_t *)b = (tex_builder_t){.dev = ((tex_builder_t *)b)->dev, .d = {.target = NVN_TEXTURE_TARGET_2D, .width = 1, .height = 1, .depth = 1, .levels = 1}};
}
SETTER(nvnTextureBuilderSetDevice, NVNtextureBuilder, tex_builder_t, dev, NVNdevice *)
SETTER(nvnTextureBuilderSetFlags, NVNtextureBuilder, tex_builder_t, d.flags, int)
SETTER(nvnTextureBuilderSetTarget, NVNtextureBuilder, tex_builder_t, d.target, NVNtextureTarget)
SETTER(nvnTextureBuilderSetDepth, NVNtextureBuilder, tex_builder_t, d.depth, int)
SETTER(nvnTextureBuilderSetLevels, NVNtextureBuilder, tex_builder_t, d.levels, int)
SETTER(nvnTextureBuilderSetFormat, NVNtextureBuilder, tex_builder_t, d.format, NVNformat)
SETTER(nvnTextureBuilderSetSamples, NVNtextureBuilder, tex_builder_t, d.samples, int)
SETTER(nvnTextureBuilderSetStride, NVNtextureBuilder, tex_builder_t, d.stride, ptrdiff_t)
NVN(nvnTextureBuilderSetSize3D, void, NVNtextureBuilder *b, int w, int h, int d) {
    nvn_texdesc *o = &((tex_builder_t *)b)->d; o->width = (uint32_t)w; o->height = (uint32_t)h; o->depth = (uint32_t)d;
}
NVN(nvnTextureBuilderSetSize2D, void, NVNtextureBuilder *b, int w, int h) { h_nvnTextureBuilderSetSize3D(b, w, h, 1); }
NVN(nvnTextureBuilderSetSize1D, void, NVNtextureBuilder *b, int w) { h_nvnTextureBuilderSetSize3D(b, w, 1, 1); }
NVN(nvnTextureBuilderSetSwizzle, void, NVNtextureBuilder *b, NVNtextureSwizzle r, NVNtextureSwizzle g, NVNtextureSwizzle bl, NVNtextureSwizzle a) {
    nvn_texdesc *d = &((tex_builder_t *)b)->d; const uint8_t s[4] = {(uint8_t)r, (uint8_t)g, (uint8_t)bl, (uint8_t)a}; memcpy(d->swz, s, 4); d->swz_set = 1;
}
NVN(nvnTextureBuilderSetDepthStencilMode, void, NVNtextureBuilder *b, NVNtextureDepthStencilMode m) {
    (void)b; if (m) RED_ONCE("a depth-stencil texture sampled as stencil is not modelled");
}
NVN(nvnTextureBuilderSetStorage, void, NVNtextureBuilder *b, NVNmemoryPool *p, ptrdiff_t off) {
    ((tex_builder_t *)b)->pool = (pool_t *)p; ((tex_builder_t *)b)->off = off;
}
// byte 0: log2 of the block's height and depth (nvn_tex.c); the others were 0 in every one seen
NVN(nvnTextureBuilderSetPackagedTextureLayout, void, NVNtextureBuilder *b, const NVNpackagedTextureLayout *l) {
    tex_builder_t *o = (tex_builder_t *)b; o->has_layout = l != NULL; o->d.pkg_layout = l ? 0x100 | l->layout[0] : 0;
    if (l && l->layout[1]) RED_ONCE("a packaged texture layout with byte 1 = %#x", l->layout[1]);
}
static nvn_texlayout builder_layout(const NVNtextureBuilder *b) {
    nvn_texlayout l; nvn_tex_layout(&((const tex_builder_t *)b)->d, &l);
    if (!l.bpb) LOG("[red] a texture of format %#x, which is not known", ((const tex_builder_t *)b)->d.format); return l;
}
NVN(nvnTextureBuilderGetStorageSize, size_t, const NVNtextureBuilder *b) { return builder_layout(b).size; }
NVN(nvnTextureBuilderGetStorageAlignment, size_t, const NVNtextureBuilder *b) { return builder_layout(b).align; }
// The console's depth-culling storage, which the host does not use. Not 0: Unity's allocator makes that 1 byte, and the textures after it no longer fit (main+0x99d6c0)
enum { ZCULL_SIZE = 0x1000 };
NVN(nvnTextureBuilderGetZCullStorageSize, size_t, const NVNtextureBuilder *b) { (void)b; return ZCULL_SIZE; }
NVN(nvnTextureGetZCullStorageSize, size_t, const NVNtexture *t) { (void)t; return ZCULL_SIZE; }

// Recorded commands point at a host copy of the texture object: the game may reuse the object's memory before the list runs. One for each texture (about 130 bytes), kept
static const tex_t *tex_snap(const NVNtexture *nt) {
    static nvn_hmap snaps; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; const tex_t *t = (const tex_t *)nt; if (!t || !t->serial) return NULL;
    pthread_mutex_lock(&mu); if (!snaps.klen) nvn_hm_init(&snaps, sizeof t->serial);
    tex_t *copy = nvn_hm_get(&snaps, &t->serial);
    if (!copy) { copy = malloc(sizeof *copy); if (!copy) die("a texture's copy"); *copy = *t; nvn_hm_put(&snaps, &t->serial, copy); }
    pthread_mutex_unlock(&mu); return copy;
}
NVN(nvnTextureInitialize, NVNboolean, NVNtexture *t, const NVNtextureBuilder *b) {
    const tex_builder_t *s = (const tex_builder_t *)b; tex_t *o = (tex_t *)t; nvn_texlayout l = builder_layout(b);
    *o = (tex_t){.magic = MAGIC('T', 'E', 'X', 0), .d = s->d, .size = (uint32_t)l.size, .layer_size = (uint32_t)l.layer_size, .has_layout = s->has_layout, .pool = s->pool, .off = s->off,
                 .mem = s->pool ? s->pool->mem + s->off : NULL, .serial = nvn_new_serial()};
    mtl_tex_live(o); return 1;
}
NVN(nvnTextureFinalize, void, NVNtexture *t) { mtl_tex_release((tex_t *)t); ((tex_t *)t)->magic = 0; }
GETTER(nvnTextureGetFlags, NVNtextureFlags, NVNtexture, tex_t, d.flags)
GETTER(nvnTextureGetWidth, int, NVNtexture, tex_t, d.width)
GETTER(nvnTextureGetHeight, int, NVNtexture, tex_t, d.height)
GETTER(nvnTextureGetDepth, int, NVNtexture, tex_t, d.depth)
GETTER(nvnTextureGetLevels, int, NVNtexture, tex_t, d.levels)
GETTER(nvnTextureGetTarget, NVNtextureTarget, NVNtexture, tex_t, d.target)
GETTER(nvnTextureGetFormat, NVNformat, NVNtexture, tex_t, d.format)
GETTER(nvnTextureGetSamples, int, NVNtexture, tex_t, d.samples)
GETTER(nvnTextureGetStride, ptrdiff_t, NVNtexture, tex_t, d.stride)
GETTER(nvnTextureGetStorageSize, int, NVNtexture, tex_t, size)
GETTER(nvnTextureGetMemoryOffset, ptrdiff_t, NVNtexture, tex_t, off)
GETTER(nvnTextureGetMemoryPool, const NVNmemoryPool *, NVNtexture, tex_t, pool)   // (by value in nvn.h, but the game takes a pointer: main+0x9c07c4)
NVN(nvnTextureGetDepthStencilMode, NVNtextureDepthStencilMode, const NVNtexture *t) { (void)t; return NVN_TEXTURE_DEPTH_STENCIL_MODE_DEPTH; }
NVN(nvnTextureGetSwizzle, void, const NVNtexture *t, NVNtextureSwizzle *r, NVNtextureSwizzle *g, NVNtextureSwizzle *b, NVNtextureSwizzle *a) {
    static const uint8_t identity[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A};
    const nvn_texdesc *d = &((const tex_t *)t)->d; const uint8_t *s = d->swz_set ? d->swz : identity;
    *r = (NVNtextureSwizzle)s[0]; *g = (NVNtextureSwizzle)s[1]; *b = (NVNtextureSwizzle)s[2]; *a = (NVNtextureSwizzle)s[3];
}

// ---------- Views: what is not set comes from the texture ----------
NVN(nvnTextureViewSetDefaults, void, NVNtextureView *v) { *(view_t *)v = (view_t){0}; }
NVN(nvnTextureViewSetLevels, void, NVNtextureView *v, int base, int n) {
    view_t *o = (view_t *)v; o->set_levels = 1; o->base_level = (uint8_t)base; o->nlevels = (uint8_t)n;
}
NVN(nvnTextureViewSetLayers, void, NVNtextureView *v, int min, int n) {
    view_t *o = (view_t *)v; o->set_layers = 1; o->min_layer = (uint16_t)min; o->nlayers = (uint16_t)n;
}
NVN(nvnTextureViewSetFormat, void, NVNtextureView *v, NVNformat f) { view_t *o = (view_t *)v; o->set_format = 1; o->format = (uint16_t)f; }
NVN(nvnTextureViewSetTarget, void, NVNtextureView *v, NVNtextureTarget t) { (void)v; (void)t; }   // (the shader's declaration says how it reads the texture)
NVN(nvnTextureViewSetSwizzle, void, NVNtextureView *v, NVNtextureSwizzle r, NVNtextureSwizzle g, NVNtextureSwizzle b, NVNtextureSwizzle a) {
    view_t *o = (view_t *)v; o->set_swz = 1; o->swz_r = r; o->swz_g = g; o->swz_b = b; o->swz_a = a;
}

// ---------- Texels written by the CPU ----------
NVN(nvnTextureWriteTexels, void, const NVNtexture *nt, const NVNtextureView *nv, const NVNcopyRegion *r, const void *src) {   // rows without gaps
    const tex_t *t = (const tex_t *)nt; const view_t *v = (const view_t *)nv;
    unsigned level = v && v->set_levels ? v->base_level : 0, layer = v && v->set_layers ? v->min_layer : 0;
    int bw, bh;
    size_t block = (size_t)nvn_fmt_bpb(t->d.format, &bw, &bh), row = (size_t)((r->width + bw - 1) / bw) * block, rows = (size_t)((r->height + bh - 1) / bh);
    int slices = MAX(r->depth, 1);
    bool volume = t->d.target == NVN_TEXTURE_TARGET_3D; uint32_t x = (uint32_t)((size_t)(r->xoffset / bw) * block), y = (uint32_t)(r->yoffset / bh);
    int bad = 0;
    gfx_enter();
    for (int i = 0; i < slices; i++)
        bad |= nvn_region_move(&t->d, level, volume ? 0 : layer + (unsigned)(r->zoffset + i), t->mem, (uint8_t *)(uintptr_t)src + (size_t)i * rows * row, row, rows * row, x, y, volume ? (uint32_t)(r->zoffset + i) : 0,
                               (uint32_t)row, (uint32_t)rows, 1, false);
    mtl_tex_written(t); gfx_leave();
    if (bad) LOG("[red] WriteTexels: a region outside the texture (format %#x, %ux%u)", t->d.format, t->d.width, t->d.height);
}
