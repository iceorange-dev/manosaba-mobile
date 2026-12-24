// The file side of the iCloud save sync: the save folder against one cloud folder, which cloud.m finds and has downloaded.
// A unit is one file of the save that matches the game's save_sync patterns; its pack in the cloud ("Saves_v1%2FGlobalSave.nson.pack") is replaced
// whole, and a pack with the deleted flag marks a deletion. Its stamp is when the game wrote it: the file's modification time, which a download
// restores. The state file keeps each unit as the last sync left it, which tells whose side changed.
// Nothing is lost: a copy that is replaced or deleted goes to the backup folder as <pack name>-<stamp>, the newest 3 of a unit; when that cannot be
// done, nothing is replaced.
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <glob.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "cloud.h"
#include "dm.h"

enum { MAX_UNITS = 512, UNIT = 256, PATH = 1600, MAX_FILE = 64 << 20, KEPT = 3 };
typedef struct { bool exists, deleted; uint64_t stamp, hash; uint32_t size; uint8_t *data; } copy;   // of a unit, here or in the cloud
typedef struct { char unit[UNIT]; uint64_t hash, stamp; int deleted; } record;                       // a line of the state file
typedef struct { const char *save, *cloud, *bak; bool at_launch; uint64_t now_ms; } job;
static const char k_magic[8] = {'D', 'M', 'P', 'K', '1', '\n'};

static uint64_t fnv(uint64_t h, const void *p, size_t n) { const uint8_t *b = p; while (n--) h = (h ^ *b++) * 0x100000001b3ull; return h; }
static uint64_t hash_of(const char *unit, const copy *c) { return fnv(fnv(0xcbf29ce484222325ull, unit, strlen(unit) + 1), c->data, c->size); }

// ---------- Names ----------
static void pack_name(const char *unit, char *out, size_t n) {
    size_t k = 0;
    for (const char *p = unit; *p && k + 4 < n; p++) {
        if (*p == '/' || *p == '%') k += (size_t)snprintf(out + k, n - k, "%%%02X", *p); else out[k++] = *p;
    }
    out[k] = 0;
}
static bool unit_of_pack(const char *name, char out[UNIT]) {
    size_t n = strlen(name), k = 0; unsigned c;
    if (*name == '.' || n < 6 || strcmp(name + n - 5, ".pack")) return false;
    for (size_t i = 0; i < n - 5 && k + 1 < UNIT; i++) {
        if (name[i] == '%' && sscanf(name + i + 1, "%2X", &c) == 1) { out[k++] = (char)c; i += 2; } else out[k++] = name[i];
    }
    out[k] = 0; return true;
}
static bool matches(const char *unit, const char *const *pat, int npat) {
    for (int i = 0; i < npat; i++) if (!fnmatch(pat[i], unit, FNM_PATHNAME | FNM_PERIOD)) return true;
    return false;
}

// ---------- Copies ----------
static bool read_bytes(FILE *f, void *to, size_t n) { return !n || fread(to, n, 1, f) == 1; }
static bool write_bytes(FILE *f, const void *from, size_t n) { return !n || fwrite(from, n, 1, f) == 1; }
static bool read_data(FILE *f, copy *c) {
    c->data = c->size <= MAX_FILE ? malloc(c->size + 1) : NULL; return c->data && read_bytes(f, c->data, c->size);
}
// Both return false when the copy is there but cannot be read
static bool read_here(const char *save, const char *unit, copy *c) {
    char path[PATH]; struct stat st; snprintf(path, sizeof path, "%s/%s", save, unit); *c = (copy){0};
    if (stat(path, &st)) return errno == ENOENT;
    FILE *f = fopen(path, "rb"); if (!f) return false;
    c->exists = true; c->size = (uint32_t)st.st_size;
    c->stamp = (uint64_t)st.st_mtimespec.tv_sec * 1000 + (uint64_t)st.st_mtimespec.tv_nsec / 1000000;
    bool ok = read_data(f, c); fclose(f);
    if (ok) c->hash = hash_of(unit, c);
    return ok;
}
// Pack: magic, stamp u64, flags u32 (1 deleted), number of files u32 (0 or 1); the file: path length u16, path, modification time u64, size u32, bytes
static bool read_pack(const char *path, const char *unit, copy *c) {
    char magic[8], name[UNIT] = ""; uint32_t flags, files; uint16_t length; uint64_t written; *c = (copy){0};
    FILE *f = fopen(path, "rb"); if (!f) return errno == ENOENT;
    bool ok = read_bytes(f, magic, 8) && !memcmp(magic, k_magic, 8) && read_bytes(f, &c->stamp, 8) && read_bytes(f, &flags, 4)
        && read_bytes(f, &files, 4) && files == !(flags & 1);
    if (ok && files) ok = read_bytes(f, &length, 2) && length < UNIT && read_bytes(f, name, length) && !strcmp(name, unit)
        && read_bytes(f, &written, 8) && read_bytes(f, &c->size, 4) && read_data(f, c);
    fclose(f);
    c->exists = ok; c->deleted = ok && flags & 1;
    if (ok && files) c->hash = hash_of(unit, c);
    return ok;
}
static bool write_pack(const char *path, const char *unit, const copy *c) {   // renamed into place: the cloud sees whole packs only
    char part[PATH]; snprintf(part, sizeof part, "%s.tmp", path);
    uint32_t flags = c->deleted, files = !c->deleted; uint16_t length = (uint16_t)strlen(unit);
    FILE *f = fopen(part, "wb"); if (!f) return false;
    bool ok = write_bytes(f, k_magic, 8) && write_bytes(f, &c->stamp, 8) && write_bytes(f, &flags, 4) && write_bytes(f, &files, 4);
    if (files) ok = ok && write_bytes(f, &length, 2) && write_bytes(f, unit, length) && write_bytes(f, &c->stamp, 8) && write_bytes(f, &c->size, 4)
        && write_bytes(f, c->data, c->size);
    if (fclose(f) || !ok || rename(part, path)) { unlink(part); return false; }
    return true;
}
static bool write_file(const char *path, const copy *c) {
    FILE *f = fopen(path, "wb"); if (!f) return false;
    bool ok = write_bytes(f, c->data, c->size); if (fclose(f)) ok = false;
    const struct timeval t = {(time_t)(c->stamp / 1000), (int)(c->stamp % 1000) * 1000}, both[2] = {t, t};
    return ok && !utimes(path, both);
}

// ---------- The backup ----------
static void backup_path(const char *bak, const char *unit, uint64_t stamp, char out[PATH]) {
    char name[UNIT * 3]; pack_name(unit, name, sizeof name); mkdir(bak, 0755);
    snprintf(out, PATH, "%s/%s-%llu", bak, name, (unsigned long long)stamp);
}
static void prune_backup(const char *bak, const char *unit) {
    char name[UNIT * 3], path[PATH]; pack_name(unit, name, sizeof name); size_t n = strlen(name);
    for (;;) {
        DIR *d = opendir(bak); int found = 0; unsigned long long oldest = ~0ull;
        for (struct dirent *e; d && (e = readdir(d));) if (e->d_type == DT_REG && !strncmp(e->d_name, name, n) && e->d_name[n] == '-') {
            unsigned long long t = strtoull(e->d_name + n + 1, NULL, 10); found++; if (t < oldest) oldest = t;
        }
        if (d) closedir(d);
        backup_path(bak, unit, oldest, path);
        if (found <= KEPT || remove(path)) return;
    }
}
static bool backup(const char *bak, const char *unit, const copy *c) {
    char path[PATH]; backup_path(bak, unit, c->stamp, path);
    if (!write_file(path, c)) {
        unlink(path); LOG("[red] iCloud sync: %s: cannot write the backup %s (%s): left as it is", unit, path, strerror(errno)); return false;
    }
    prune_backup(bak, unit); return true;
}

// ---------- One unit ----------
enum action { LEAVE, RECORD, UPLOAD, DOWNLOAD, DELETE_HERE, MARK_DELETED };
static enum action decide(const copy *here, const copy *there, const record *last, bool at_launch) {
    // the save changes at launch only, before the game reads it
    const enum action take = !at_launch ? LEAVE : there->deleted ? DELETE_HERE : DOWNLOAD;
    const bool changed_here = here->exists ? !last || last->deleted || here->hash != last->hash : last && !last->deleted;
    const bool changed_there = there->exists && (!last || there->stamp != last->stamp || there->deleted != last->deleted);
    if (!here->exists) {
        if (!there->exists) return LEAVE;
        if (there->deleted) return RECORD;
        // Gone while the game runs: the player deleted it. Gone at launch: the folder was lost, and a marker would delete the save on every device
        return changed_here && !changed_there && !at_launch ? MARK_DELETED : take;
    }
    if (!there->exists) return UPLOAD;
    if (!there->deleted && here->hash == there->hash) return RECORD;
    if (!last && !there->deleted) return take;                       // the first sync of this device: the cloud's
    if (changed_here != changed_there) return changed_here ? UPLOAD : take;
    return there->stamp > here->stamp ? take : UPLOAD;
}
static bool download(const job *s, const char *unit, const char *path, const copy *here, const copy *there) {
    char part[PATH], dir[PATH]; snprintf(part, sizeof part, "%s/.cloudin", s->save);
    for (const char *slash = path + strlen(s->save); (slash = strchr(slash + 1, '/'));) {
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - path), path); mkdir(dir, 0755);
    }
    if (write_file(part, there) && (!here->exists || backup(s->bak, unit, here)) && !rename(part, path)) return true;
    unlink(part); return false;
}
// Returns whether it acted; *r becomes what the state file keeps
static bool sync_unit(const job *s, const char *unit, const char *pack, record *last, record *r) {
    char there_path[PATH], here_path[PATH]; copy here, there; bool done = true;
    snprintf(there_path, sizeof there_path, "%s/%s", s->cloud, pack); snprintf(here_path, sizeof here_path, "%s/%s", s->save, unit);
    const copy marker = {.exists = true, .deleted = true, .stamp = s->now_ms}, *now = &there;
    enum action act = LEAVE;
    const bool readable_here = read_here(s->save, unit, &here), readable_there = read_pack(there_path, unit, &there);
    if (readable_here && readable_there) act = decide(&here, &there, last, s->at_launch);
    else LOG("[red] iCloud sync: %s: a copy cannot be read, left alone", unit);
    switch (act) {
    case LEAVE: now = NULL; break;
    case RECORD: break;
    case UPLOAD: {
        bool newer_there = there.exists && !there.deleted && (!last || there.stamp != last->stamp || last->deleted);
        done = (!newer_there || backup(s->bak, unit, &there)) && write_pack(there_path, unit, &here); now = &here; break;
    }
    case DOWNLOAD: done = download(s, unit, here_path, &here, &there); break;
    case DELETE_HERE: done = backup(s->bak, unit, &here) && !unlink(here_path); break;
    case MARK_DELETED: done = write_pack(there_path, unit, &marker); now = &marker; break;
    }
    if (now && done) { strlcpy(r->unit, unit, UNIT); r->hash = now->deleted ? 0 : now->hash; r->stamp = now->stamp; r->deleted = now->deleted; }
    static const char *const did[] = {[UPLOAD] = "uploaded", [DOWNLOAD] = "downloaded", [DELETE_HERE] = "deleted on another device, so here too",
                                      [MARK_DELETED] = "deleted here, marked in the cloud"};
    if (act > RECORD) LOG("%siCloud sync: %s: %s%s", done ? "" : "[red] ", unit, did[act], done ? "" : ": failed, nothing changed");
    free(here.data); free(there.data);
    return act > RECORD && done;
}

// ---------- All of them ----------
static int load_state(const char *path, record *r) {
    char line[UNIT + 80]; int n = 0; FILE *f = fopen(path, "r");
    while (f && n < MAX_UNITS && fgets(line, sizeof line, f)) {
        unsigned long long hash, stamp;
        if (sscanf(line, "%255[^\t]\t%llx\t%llu\t%d", r[n].unit, &hash, &stamp, &r[n].deleted) == 4) { r[n].hash = hash; r[n].stamp = stamp; n++; }
    }
    if (f) fclose(f);
    return n;
}
static void save_state(const char *path, const record *r, int n) {
    char part[PATH]; snprintf(part, sizeof part, "%s.tmp", path); FILE *f = fopen(part, "w"); if (!f) return;
    for (int i = 0; i < n; i++) if (*r[i].unit)
        fprintf(f, "%s\t%llx\t%llu\t%d\n", r[i].unit, (unsigned long long)r[i].hash, (unsigned long long)r[i].stamp, r[i].deleted);
    if (fclose(f) || rename(part, path)) unlink(part);
}
static int find(const record *r, int n, const char *unit) { for (int i = 0; i < n; i++) if (!strcmp(r[i].unit, unit)) return i; return -1; }
static void add(record *r, int *n, const char *unit) {
    if (*n == MAX_UNITS || strlen(unit) >= UNIT || find(r, *n, unit) >= 0) return;
    r[*n] = (record){0}; strlcpy(r[(*n)++].unit, unit, UNIT);
}
int dm_cloud_sync(const char *save, const char *cloud, const char *bak, const char *statef, const char *const *pat, int npat,
                  bool at_launch, uint64_t now_ms, bool (*ready)(const char *pack)) {
    static record last[MAX_UNITS], units[MAX_UNITS]; int nlast = load_state(statef, last), n = 0, acts = 0; char path[PATH], unit[UNIT];
    for (int i = 0; i < npat; i++) {
        glob_t g; snprintf(path, sizeof path, "%s/%s", save, pat[i]);
        if (!glob(path, 0, NULL, &g)) for (size_t k = 0; k < g.gl_pathc; k++) add(units, &n, g.gl_pathv[k] + strlen(save) + 1);
        globfree(&g);
    }
    DIR *d = opendir(cloud);
    for (struct dirent *e; d && (e = readdir(d));) if (unit_of_pack(e->d_name, unit) && matches(unit, pat, npat)) add(units, &n, unit);
    if (d) closedir(d);
    for (int i = 0; i < nlast; i++) if (matches(last[i].unit, pat, npat)) add(units, &n, last[i].unit);
    const job s = {save, cloud, bak, at_launch, now_ms};
    for (int i = 0; i < n; i++) {
        char pack[UNIT * 3 + 8]; strlcpy(unit, units[i].unit, UNIT); pack_name(unit, pack, UNIT * 3); strcat(pack, ".pack");
        int was = find(last, nlast, unit); units[i] = was < 0 ? (record){0} : last[was];
        if (ready && !ready(pack)) LOG("iCloud sync: %s: not downloaded yet, left alone", unit);
        else acts += sync_unit(&s, unit, pack, was < 0 ? NULL : &last[was], &units[i]);
    }
    save_state(statef, units, n);
    return acts;
}

uint64_t dm_cloud_pack_stamp(const char *pack) {
    char head[16]; uint64_t stamp = 0; FILE *f = fopen(pack, "rb");
    if (f && read_bytes(f, head, 16) && !memcmp(head, k_magic, 8)) memcpy(&stamp, head + 8, 8);
    if (f) fclose(f);
    return stamp;
}
bool dm_cloud_backup_pack(const char *bak, const char *pack, const char *name) {
    char unit[UNIT]; copy c = {0};
    bool ok = unit_of_pack(name, unit) && read_pack(pack, unit, &c) && c.exists && (c.deleted || backup(bak, unit, &c));
    free(c.data); return ok;
}
