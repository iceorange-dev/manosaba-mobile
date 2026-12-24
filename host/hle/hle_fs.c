// nn::fs on the host's file system. A mount name is a host folder: rom the game's files, save the player's save, others in the temporary folder.
// A save is a transaction, as on the console: the game works in a copy (<save>.work) and Commit exchanges a clone of that with the committed folder in one
// step, so that a crash, or a full disk, leaves the last commit as it was. File and directory handles are 8 bytes passed by value.
#include "hle_local.h"
#include "front.h"
#include "game.h"
#include "plat.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

typedef enum { MOUNT_READ_ONLY, MOUNT_SCRATCH, MOUNT_SAVE } mount_kind;
typedef struct { char name[32], folder[1024]; mount_kind kind; } mount;
enum { MAX_MOUNTS = 16 };
static mount g_mount[MAX_MOUNTS];   // (they stay: Unmount does nothing)
static int g_mounts;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;   // mounts, and names against renames and commits

static mount *mount_named(const char *name, size_t length) {
    for (mount *m = g_mount; m < g_mount + g_mounts; m++)
        if (strlen(m->name) == length && !memcmp(m->name, name, length)) return m;
    return NULL;
}
static Result mount_add(const char *name, const char *folder, mount_kind kind) {   // holding g_lock
    if (mount_named(name, strlen(name))) return RES_OK;
    if (g_mounts == MAX_MOUNTS) die("more than %d mounts", MAX_MOUNTS);
    mount *m = &g_mount[g_mounts++];
    strlcpy(m->name, name, sizeof m->name);
    strlcpy(m->folder, folder, sizeof m->folder);
    m->kind = kind;
    LOG("mounted %s: %s", name, folder);
    return RES_OK;
}

// ---------- Paths: "rom:/Data/x" ----------
static const mount *path_mount(const char *path, const char **rest) {   // (.NET puts a slash before the name)
    while (*path == '/') path++;
    const char *colon = strchr(path, ':');
    if (!colon) return NULL;
    *rest = colon + 1;
    return mount_named(path, (size_t)(colon - path));
}
typedef struct { const mount *mount; char at[1300]; } host_path;
static bool to_host(const char *path, host_path *out) {   // false: errno
    const char *rest;
    out->mount = path_mount(path, &rest);
    errno = ENOENT;
    return out->mount && snprintf(out->at, sizeof out->at, "%s/%s", out->mount->folder, rest) < (int)sizeof out->at;
}
int dm_fs_host_file(const char *path, char *out, size_t n) {
    HOLD(&g_lock);
    host_path p;
    return to_host(path, &p) && !access(p.at, F_OK) && strlcpy(out, p.at, n) < n;
}
static Result failed(const char *what, const char *path) {   // from errno
    switch (errno) {
    case ENOENT: case ENOTDIR: return RES_PATH_NOT_FOUND;
    case EEXIST: return RES_PATH_EXISTS;
    default: LOG("[red] file system: %s %s: errno %d", what, path, errno); return RES_FAIL;
    }
}
static Result done(int status, const char *what, const char *path) { return status ? failed(what, path) : RES_OK; }

// p = the host's path of a guest path, the lock held until the function returns. To create: "it exists" comes before "read-only", the one failure the
// game expects of it
#define PATH(path) HOLD(&g_lock); host_path p; if (!to_host(path, &p)) return failed("path", path)
#define PATH_TO_CHANGE(path) PATH(path); if (p.mount->kind == MOUNT_READ_ONLY) return RES_FAIL
#define PATH_TO_CREATE(path) PATH(path); if (!access(p.at, F_OK)) return RES_PATH_EXISTS; if (p.mount->kind == MOUNT_READ_ONLY) return RES_FAIL

static int remove_entry(const char *path, const struct stat *st, int type, struct FTW *at) { (void)st; (void)type; (void)at; return remove(path); }
static int remove_inside(const char *path, const struct stat *st, int type, struct FTW *at) { (void)st; (void)type; return at->level ? remove(path) : 0; }
static int remove_tree(const char *path) { return nftw(path, remove_entry, 16, FTW_DEPTH | FTW_PHYS); }
static int remove_if_there(const char *path) { return access(path, F_OK) ? 0 : remove_tree(path); }

// ---------- The save ----------
void (*g_dm_save_commit_hook)(const char *folder);                          // cloud.m: after a commit
typedef struct { char committed[1024], work[1100], fresh[1100]; } save_folders;
static save_folders g_save;
static _Atomic bool g_save_written;   // since the last commit
static _Atomic int g_save_error;      // the first write since then that failed: errno. The game does not look, and would commit a file cut short
int dm_fs_save_pending(void) { return atomic_load(&g_save_written); }
static void save_failed(int error) { int none = 0; atomic_compare_exchange_strong(&g_save_error, &none, error ? error : EIO); }

static int save_folder(char *out, size_t n) {   // made if it is not there
    strlcpy(out, dm_cfg()->save, n);
    for (size_t k = strlen(out); k > 1 && out[k - 1] == '/'; k--) out[k - 1] = 0;
    return mkdir(out, 0755) && errno != EEXIST;
}
static Result mount_save(const char *name) {
    save_folders *s = &g_save;
    HOLD(&g_lock);
    if (mount_named(name, strlen(name))) return RES_OK;
    bool ready = !save_folder(s->committed, sizeof s->committed);
    snprintf(s->work, sizeof s->work, "%s.work", s->committed);
    snprintf(s->fresh, sizeof s->fresh, "%s.new", s->committed);
    if (ready && !remove_if_there(s->work) && !remove_if_there(s->fresh) && !dm_clone_tree(s->committed, s->work)) return mount_add(name, s->work, MOUNT_SAVE);
    int error = errno;
    LOG("[red] the save cannot be copied (errno %d): the game reads it and cannot write it", error);
    front_save_failed(error);
    return mount_add(name, s->committed, MOUNT_READ_ONLY);
}
static int replace(const char *folder, const char *with) {   // a clone of `with` takes folder's place in one step
    save_folders *s = &g_save;
    if (remove_if_there(s->fresh)) return -1;
    if (dm_clone_tree(with, s->fresh) || dm_rename_swap(s->fresh, folder)) {
        int error = errno;
        remove_if_there(s->fresh);
        errno = error;
        return -1;
    }
    remove_tree(s->fresh);   // what was there before
    return 0;
}
static Result refuse_commit(int error) {   // the game goes on from the last commit
    LOG("[red] a write to the save failed (errno %d): not committed", error);
    if (replace(g_save.work, g_save.committed)) save_failed(error);   // the copy is still the damaged one: nor is the next commit
    front_save_failed(error);
    return RES_FAIL;
}
static Result commit(const char *name) {
    HOLD(&g_lock);
    const mount *m = mount_named(name, strlen(name));
    if (!m || m->kind != MOUNT_SAVE) return RES_OK;
    atomic_store(&g_save_written, false);
    int error = atomic_exchange(&g_save_error, 0);
    if (error) return refuse_commit(error);
    if (replace(g_save.committed, g_save.work)) {
        LOG("[red] the save was not committed: errno %d", errno);
        return RES_FAIL;
    }
    LOG("save committed");
    if (g_dm_save_commit_hook) g_dm_save_commit_hook(g_save.committed);
    return RES_OK;
}
static Result commit_all(const char *const *names, int n) {
    Result first = RES_OK;
    for (int i = 0; i < n; i++) {
        Result r = commit(names[i]);
        if (!first) first = r;
    }
    return first;
}
static Result make_save(void) {
    char folder[1024];
    if (save_folder(folder, sizeof folder)) failed("save folder", folder);
    return RES_OK;
}
static bool has_save(void) { return !access(dm_cfg()->save, F_OK); }
static bool has_save_of(uint64_t program) { return program == dm_game.program_id && has_save(); }
static Result mount_save_read_only(const char *name, uint64_t program) {
    HOLD(&g_lock);
    return program == dm_game.program_id ? mount_add(name, dm_cfg()->save, MOUNT_READ_ONLY) : RES_TARGET_NOT_FOUND;
}

// ---------- Other mounts ----------
static Result mount_rom(const char *name) { HOLD(&g_lock); return mount_add(name, dm_cfg()->romfs, MOUNT_READ_ONLY); }
static size_t ram_disk_buffer(void) { return 0x1000; }
static Result mount_ram_disk(const char *name) {   // empty at every mount
    HOLD(&g_lock);
    char folder[1100];
    snprintf(folder, sizeof folder, "%s/ramdisk_%s", dm_cfg()->temp, name);
    mkdir(dm_cfg()->temp, 0755);
    remove_if_there(folder);
    return mkdir(folder, 0755) ? failed("mkdir", folder) : mount_add(name, folder, MOUNT_SCRATCH);
}
static bool is_mounted(const char *name) { HOLD(&g_lock); return mount_named(name, strlen(name)); }
static bool path_is_mounted(const char *path) { HOLD(&g_lock); const char *rest; return path && path_mount(path, &rest); }
static Result length_limit(size_t *out) { *out = 0x300; return RES_OK; }   // the SDK's own, when a file system gives none
static Result no_utf16_limit(bool *has, size_t *out) { *has = false; *out = 0; return RES_OK; }

// ---------- Files: a handle is the file descriptor. 0 is never one of them: what the game goes on with after an open that failed ----------
enum { OPEN_READ = 1, OPEN_WRITE = 2, OPEN_APPEND = 4, MAX_FILES = 65536 };
static struct { uint8_t mode; bool in_save; } g_file[MAX_FILES];

static Result file_open(uint64_t *out, const char *path, int mode) {
    PATH(path);
    bool writes = mode & (OPEN_WRITE | OPEN_APPEND);
    if (writes && p.mount->kind == MOUNT_READ_ONLY) return RES_FAIL;
    int fd = open(p.at, !writes ? O_RDONLY : mode & OPEN_READ ? O_RDWR : O_WRONLY);
    if (fd < 0) return failed("open", p.at);
    struct stat st;
    if (fstat(fd, &st) || S_ISDIR(st.st_mode)) { close(fd); return RES_PATH_NOT_FOUND; }
    if (fd >= MAX_FILES) die("file descriptor %d", fd);
    g_file[fd].mode = (uint8_t)mode;
    g_file[fd].in_save = p.mount->kind == MOUNT_SAVE;
    *out = (uint64_t)fd;
    return RES_OK;
}
static void file_close(uint64_t file) { if (file) close((int)file); }
static int file_mode(uint64_t file) { return g_file[file % MAX_FILES].mode; }
static Result file_read(size_t *out, uint64_t file, int64_t offset, void *buffer, size_t n) {
    size_t got = 0;
    int refused = 0;
    *out = 0;
    if (!file) return RES_FAIL;
    while (got < n) {
        // The graphics layer write-protects pages it watches; a system call gets EFAULT there where a store would only fault into it. It can protect them
        // again before pread writes them
        uint8_t *to = (uint8_t *)buffer + got;
        dm_guest_write_prepare(to, n - got);
        ssize_t r = pread((int)file, to, n - got, offset + (int64_t)got);
        if (r < 0 && (errno == EINTR || (errno == EFAULT && refused++ < 8))) continue;
        if (r < 0) return failed("read", "a file");
        if (r == 0) break;
        got += (size_t)r;
    }
    *out = got;
    return RES_OK;
}
static Result file_read_all(uint64_t file, int64_t offset, void *buffer, size_t n) {   // the overload that does not tell how much
    size_t got;
    Result r = file_read(&got, file, offset, buffer, n);
    return r || got == n ? r : RES_FAIL;
}
static Result write_failed(uint64_t file, const char *what) {
    if (g_file[file % MAX_FILES].in_save) save_failed(errno);
    return failed(what, "a file");
}
static Result file_write(uint64_t file, int64_t offset, const void *buffer, size_t n) {
    if (!file) return RES_FAIL;
    if (g_file[file % MAX_FILES].in_save) atomic_store(&g_save_written, true);
    for (size_t put = 0; put < n;) {
        ssize_t r = pwrite((int)file, (const uint8_t *)buffer + put, n - put, offset + (int64_t)put);
        if (r < 0 && errno == EINTR) continue;
        if (r == 0) errno = ENOSPC;
        if (r <= 0) return write_failed(file, "write");
        put += (size_t)r;
    }
    return RES_OK;
}
static Result file_size(int64_t *out, uint64_t file) {
    struct stat st;
    if (!file || fstat((int)file, &st)) return RES_FAIL;
    *out = st.st_size;
    return RES_OK;
}
static Result file_set_size(uint64_t file, int64_t size) {
    if (!file) return RES_FAIL;
    return ftruncate((int)file, size) ? write_failed(file, "set size") : RES_OK;
}

// ---------- Names ----------
static Result file_create(const char *path, int64_t size) {
    PATH_TO_CREATE(path);
    int fd = open(p.at, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return failed("create", p.at);
    int bad = ftruncate(fd, size), error = errno;
    close(fd);
    if (bad) unlink(p.at);
    errno = error;
    return done(bad, "create", p.at);
}
static Result file_delete(const char *path) { PATH_TO_CHANGE(path); return done(unlink(p.at), "delete", p.at); }
static Result folder_create(const char *path) { PATH_TO_CREATE(path); return done(mkdir(p.at, 0755), "mkdir", p.at); }
static Result folder_delete(const char *path) { PATH_TO_CHANGE(path); return done(rmdir(p.at), "rmdir", p.at); }
static Result folder_delete_all(const char *path) { PATH_TO_CHANGE(path); return done(remove_tree(p.at), "delete all of", p.at); }
static Result folder_empty(const char *path) { PATH_TO_CHANGE(path); return done(nftw(p.at, remove_inside, 16, FTW_DEPTH | FTW_PHYS), "empty", p.at); }
static Result entry_rename(const char *from, const char *to) {
    PATH_TO_CHANGE(from);
    host_path q;
    if (!to_host(to, &q)) return failed("path", to);
    return access(q.at, F_OK) ? done(rename(p.at, q.at), "rename", p.at) : RES_PATH_EXISTS;
}
enum { ENTRY_FOLDER = 0, ENTRY_FILE = 1 };
static Result entry_type(int32_t *out, const char *path) {
    PATH(path);
    struct stat st;
    if (stat(p.at, &st)) return failed("stat", p.at);
    *out = S_ISDIR(st.st_mode) ? ENTRY_FOLDER : ENTRY_FILE;
    return RES_OK;
}
static Result free_space(int64_t *out, const char *path) {
    PATH(path);
    struct statvfs st;
    if (statvfs(p.at, &st)) return failed("statvfs", p.at);
    *out = (int64_t)(st.f_bavail * st.f_frsize);
    return RES_OK;
}

// ---------- Folders ----------
enum { LIST_FOLDERS = 1, LIST_FILES = 2 };
typedef struct { DIR *dir; int mode; } folder;
typedef struct { char name[0x301]; uint8_t _a[3]; int8_t type; uint8_t _b[3]; int64_t size; } folder_entry;
_Static_assert(sizeof(folder_entry) == 0x310, "nn::fs::DirectoryEntry");

static Result folder_open(folder **out, const char *path, int mode) {
    PATH(path);
    DIR *dir = opendir(p.at);
    if (!dir) return failed("opendir", p.at);
    *out = malloc(sizeof **out);
    **out = (folder){dir, mode};
    return RES_OK;
}
static bool folder_next(folder *f, folder_entry *out) {   // of the kinds it was opened for
    for (const struct dirent *e; (e = readdir(f->dir));) {
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || fstatat(dirfd(f->dir), e->d_name, &st, 0)) continue;
        bool is_folder = S_ISDIR(st.st_mode);
        if (!(f->mode & (is_folder ? LIST_FOLDERS : LIST_FILES))) continue;
        *out = (folder_entry){.type = is_folder ? ENTRY_FOLDER : ENTRY_FILE, .size = is_folder ? 0 : st.st_size};
        strlcpy(out->name, e->d_name, sizeof out->name);
        return true;
    }
    return false;
}
static Result folder_read(int64_t *count, folder_entry *out, folder *f, int64_t max) {
    *count = 0;
    if (!f) return RES_FAIL;
    while (*count < max && folder_next(f, &out[*count])) ++*count;
    return RES_OK;
}
static Result folder_count(int64_t *out, folder *f) {   // all there are, wherever the reading is
    folder_entry e;
    folder all = {fdopendir(openat(dirfd(f->dir), ".", O_RDONLY | O_DIRECTORY)), f->mode};
    if (!all.dir) return failed("opendir", "a folder");
    for (*out = 0; folder_next(&all, &e);) ++*out;
    closedir(all.dir);
    return RES_OK;
}
static void folder_close(folder *f) {
    if (!f) return;
    closedir(f->dir);
    free(f);
}

TAKEOVERS(k_fs) = {
    ANSWER("_ZN2nn2fs8MountRomEPKcPvm", mount_rom), ANSWER("_ZN2nn2fs14EnsureSaveDataERKNS_7account3UidE", make_save),
    ANSWER("_ZN2nn2fs18IsSaveDataExistingERKNS_7account3UidE", has_save),
    ANSWER("_ZN2nn2fs18IsSaveDataExistingENS_13ApplicationIdERKNS_7account3UidE", has_save_of),
    ANSWER("_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE", mount_save),
    ANSWER("_ZN2nn2fs21MountSaveDataReadOnlyEPKcNS_13ApplicationIdERKNS_7account3UidE", mount_save_read_only), ANSWER("_ZN2nn2fs6CommitEPKc", commit),
    ANSWER("_ZN2nn2fs6CommitEPKPKci", commit_all), ANSWER("_ZN2nn2fs20GetRamDiskBufferSizeEm", ram_disk_buffer),
    ANSWER("_ZN2nn2fs12MountRamDiskEPKcPvm", mount_ram_disk), ANSWER("_ZN2nn2fs9IsMountedEPKc", is_mounted),
    ANSWER("_ZN2nn2fs13IsPathMountedEPKc", path_is_mounted), ANSWER("_ZN2nn2fs16GetPathLengthMaxEPmPKc", length_limit),
    ANSWER("_ZN2nn2fs21GetEntryNameLengthMaxEPmPKc", length_limit), ANSWER("_ZN2nn2fs21GetUtf16PathLengthMaxEPbPmPKc", no_utf16_limit),
    ANSWER("_ZN2nn2fs26GetUtf16EntryNameLengthMaxEPbPmPKc", no_utf16_limit), ANSWER("_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci", file_open),
    ANSWER("_ZN2nn2fs9CloseFileENS0_10FileHandleE", file_close), ANSWER("_ZN2nn2fs15GetFileOpenModeENS0_10FileHandleE", file_mode),
    ANSWER("_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm", file_read),
    ANSWER("_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvmRKNS0_10ReadOptionE", file_read),
    ANSWER("_ZN2nn2fs8ReadFileENS0_10FileHandleElPvm", file_read_all),
    ANSWER("_ZN2nn2fs8ReadFileENS0_10FileHandleElPvmRKNS0_10ReadOptionE", file_read_all),
    ANSWER("_ZN2nn2fs9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE", file_write),
    ANSWER("_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE", file_size), ANSWER("_ZN2nn2fs11SetFileSizeENS0_10FileHandleEl", file_set_size),
    ANSWER("_ZN2nn2fs10CreateFileEPKcl", file_create), ANSWER("_ZN2nn2fs10DeleteFileEPKc", file_delete),
    ANSWER("_ZN2nn2fs15CreateDirectoryEPKc", folder_create), ANSWER("_ZN2nn2fs15DeleteDirectoryEPKc", folder_delete),
    ANSWER("_ZN2nn2fs26DeleteDirectoryRecursivelyEPKc", folder_delete_all), ANSWER("_ZN2nn2fs25CleanDirectoryRecursivelyEPKc", folder_empty),
    ANSWER("_ZN2nn2fs10RenameFileEPKcS2_", entry_rename), ANSWER("_ZN2nn2fs15RenameDirectoryEPKcS2_", entry_rename),
    ANSWER("_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", entry_type), ANSWER("_ZN2nn2fs16GetFreeSpaceSizeEPlPKc", free_space),
    ANSWER("_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci", folder_open),
    ANSWER("_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl", folder_read),
    ANSWER("_ZN2nn2fs22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE", folder_count),
    ANSWER("_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE", folder_close),
};
