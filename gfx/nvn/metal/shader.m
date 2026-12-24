// The game's shaders, translated ahead of time (gfx/tools): <key>_b.metallib with <key>_b.json, which says what each index of its argument buffer is
#include "mtl.h"
#include "../../../host/config.h"
#include "../dmsh_chain.h"

@implementation Shader @end

static NSString *folder(void) {
    static NSString *path; static dispatch_once_t once;
    dispatch_once(&once, ^{ path = [NSString stringWithFormat:@"%s/b-%s", dm_cfg()->shaders, DMSH_CHAIN]; });
    return path;
}
static NSDictionary<NSString *, NSString *> *twins(void) {   // libraries an app carries once for several shaders (gfx/tools/shader_pack.py)
    static NSMutableDictionary *map; static dispatch_once_t once;
    dispatch_once(&once, ^{
        map = [NSMutableDictionary dictionary];
        NSString *text = [NSString stringWithContentsOfFile:[folder() stringByAppendingPathComponent:@"twins.tsv"] encoding:NSUTF8StringEncoding error:nil];
        for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
            NSArray<NSString *> *names = [line componentsSeparatedByString:@"\t"]; if (names.count == 2 && ![line hasPrefix:@"#"]) map[names[0]] = names[1]; }
    });
    return map;
}

static MTLTextureType declared_type(NSString *msl) {
    struct { __unsafe_unretained NSString *prefix; MTLTextureType type; } known[] = {
        {@"texture2d_ms_array", MTLTextureType2DMultisampleArray}, {@"texture2d_ms", MTLTextureType2DMultisample}, {@"texture2d_array", MTLTextureType2DArray},
        {@"texturecube_array", MTLTextureTypeCubeArray}, {@"texturecube", MTLTextureTypeCube}, {@"texture3d", MTLTextureType3D}};
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) if ([msl hasPrefix:known[i].prefix]) return known[i].type;
    return MTLTextureType2D;
}
static NSString *parse_binding(NSDictionary *b, shader_binding *out) {   // returns what is wrong
    static NSDictionary<NSString *, NSNumber *> *kinds;
    if (!kinds) kinds = @{@"cbuf": @(BIND_UNIFORM), @"tex": @(BIND_TEXTURE), @"samp": @(BIND_SAMPLER), @"sbuf": @(BIND_STORAGE), @"img": @(BIND_IMAGE),
                          @"c1": @(BIND_CONSTANTS), @"support": @(BIND_SUPPORT), @"drvcb": @(BIND_DRIVER)};
    NSNumber *kind = kinds[b[@"kind"]]; NSNumber *slot = b[@"reg"]; if (!kind) return b[@"kind"];
    if (kind.intValue == BIND_DRIVER && [b[@"bank"] intValue] != 2) return @"driver bank 0";
    *out = (shader_binding){.kind = (bind_kind)kind.intValue, .slot = [slot isKindOfClass:NSNumber.class] ? (uint8_t)slot.intValue : 0, .arg = (uint8_t)[b[@"arg_id"] intValue],
                            .writes = [b[@"rw"] boolValue] || kind.intValue == BIND_IMAGE, .type = declared_type(b[@"msl_type"])};
    return nil;
}
static id<MTLBuffer> constant_bank(NSString *hex) {
    id<MTLBuffer> bank = [g_dev newBufferWithLength:64 << 10 options:MTLResourceStorageModeShared]; uint8_t *to = bank.contents;
    const char *digits = hex.UTF8String;
    for (NSUInteger i = 0; i < hex.length / 2; i++) { char byte[3] = {digits[2 * i], digits[2 * i + 1], 0}; to[i] = (uint8_t)strtoul(byte, NULL, 16); }
    return bank;
}

static Shader *load(NSString *key) {
    NSString *name = [key stringByAppendingString:@"_b"], *base = [folder() stringByAppendingPathComponent:name]; NSError *e = nil;
    NSString *library = [folder() stringByAppendingPathComponent:twins()[[name stringByAppendingString:@".metallib"]] ?: [name stringByAppendingString:@".metallib"]];
    NSData *json = [NSData dataWithContentsOfFile:[base stringByAppendingString:@".json"]];
    NSDictionary *j = json ? [NSJSONSerialization JSONObjectWithData:json options:0 error:&e] : nil;
    if (![j[@"chain"] isEqual:@DMSH_CHAIN]) { LOG("[red] [nvn] shader %s is not in %s (gfx/tools/dmsh_build.py makes it)", key.UTF8String, folder().UTF8String); return nil; }
    Shader *s = [Shader new]; s->key = key; s->lib = [g_dev newLibraryWithURL:[NSURL fileURLWithPath:library] error:&e];
    s->fn = [s->lib newFunctionWithName:j[@"entry"]];
    if (!s->fn) { LOG("[red] [nvn] shader %s: %s", key.UTF8String, e ? e.localizedDescription.UTF8String : "no entry point"); return nil; }
    for (NSDictionary *b in j[@"bindings"]) {
        NSString *bad = s->nbind == 32 ? @"more than 32 bindings" : parse_binding(b, &s->bind[s->nbind]);
        if (bad) { LOG("[red] [nvn] shader %s: %s is not modelled", key.UTF8String, bad.UTF8String); return nil; }
        s->nargs = MAX(s->nargs, s->bind[s->nbind].arg + 1); s->nbind++;
    }
    for (NSDictionary *v in j[@"vertex_inputs"]) s->inputs |= 1u << [v[@"location"] intValue];
    for (NSNumber *l in j[@"vi_int"]) s->int_inputs |= 1u << l.intValue;
    s->int_entry = [j[@"vi_entry"] isKindOfClass:NSString.class] ? j[@"vi_entry"] : nil;
    for (NSNumber *c in j[@"raster"][@"colors"]) s->colors |= 1u << c.intValue;
    if ([j[@"c1"] length]) s->constants = constant_bank(j[@"c1"]);
    NSArray<NSNumber *> *group = j[@"threadgroup_size"];
    if ([group isKindOfClass:NSArray.class] && group.count == 3) s->group = MTLSizeMake(group[0].unsignedIntegerValue, group[1].unsignedIntegerValue, group[2].unsignedIntegerValue);
    return s;
}

Shader *shader_get(uint64_t key) {
    static NSMutableDictionary<NSNumber *, id> *loaded; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    if (!key) return nil;
    pthread_mutex_lock(&mu);
    if (!loaded) loaded = [NSMutableDictionary dictionary];
    id s = loaded[@(key)];
    if (!s) { s = load([NSString stringWithFormat:@"%016llx", CFSwapInt64HostToBig(key)]) ?: (id)NSNull.null; loaded[@(key)] = s; }
    pthread_mutex_unlock(&mu);
    return s == NSNull.null ? nil : s;
}
