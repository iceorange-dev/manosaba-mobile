// The Android app: libdmhost.so in a NativeActivity (tools/apk.py writes the APK), which calls ANativeActivity_onCreate on the main thread. Two folders:
// the external one (Android/data/<package>/files, adb reaches it) has RomFS/, sysfont/, env.txt and the log boot.txt; the internal one (files/) the saves,
// the product and settings.txt. The host starts on a thread of its own once the game's data is there.
#include "app.h"
#include "config.h"
#include "dm.h"
#include "game.h"
#include "lang.h"
#include "logstamp.h"
#include "romfs_validate.h"
#include "settings.h"
#include <android/looper.h>
#include <android/window.h>
#include <fcntl.h>
#include <jni.h>
#include <sys/stat.h>

int dm_main(int argc, char **argv);        // host/runtime/main.c, built with -Dmain=dm_main
int dm_perf_line(char *out, size_t n);     // gfx/nvn/hle/present.inc
static ANativeActivity *g_act;
static char g_external[512], g_internal[512], g_product[600];

// ---------- The main thread's queue ----------
typedef struct { void (*fn)(void *); void *arg; } work;
static int g_queue[2] = {-1, -1};          // a pipe on the thread's looper; reading must not block it
static int on_work(int fd, int events, void *unused) { work w; while (read(fd, &w, sizeof w) == (ssize_t)sizeof w) w.fn(w.arg); return 1; }
void app_main_post(void (*fn)(void *), void *arg) {
    work w = {fn, arg}; if (write(g_queue[1], &w, sizeof w) != (ssize_t)sizeof w) LOG("[red] app: the main thread takes no work");
}

// ---------- Shell.java, on the main thread ----------
static jclass g_shell;
static bool threw(const char *what) {
    JNIEnv *E = g_act->env; if (!(*E)->ExceptionCheck(E)) return false;
    (*E)->ExceptionDescribe(E); (*E)->ExceptionClear(E); LOG("[red] app: a Java exception in %s", what); return true;
}
static void shell(const char *name, const char *signature, ...) {
    JNIEnv *E = g_act->env; jmethodID m = (*E)->GetStaticMethodID(E, g_shell, name, signature); va_list ap; va_start(ap, signature);
    if (m) (*E)->CallStaticVoidMethodV(E, g_shell, m, ap);
    va_end(ap); threw(name);
}
static unsigned shell_screen(bool width) {
    JNIEnv *E = g_act->env; jint v = (*E)->CallStaticIntMethod(E, g_shell, (*E)->GetStaticMethodID(E, g_shell, "screen", "(Z)I"), (jboolean)width);
    return threw("screen") ? 0 : (unsigned)v;
}
static void shell_string(const char *name, char *out, size_t n) {
    JNIEnv *E = g_act->env; jstring s = (*E)->CallStaticObjectMethod(E, g_shell, (*E)->GetStaticMethodID(E, g_shell, name, "()Ljava/lang/String;"));
    const char *text = !threw(name) && s ? (*E)->GetStringUTFChars(E, s, NULL) : NULL; snprintf(out, n, "%s", text ? text : "");
    if (text) (*E)->ReleaseStringUTFChars(E, s, text);
}
static void show_perf(void) { shell("showPerf", "(Z)V", (jboolean)settings_now().perf_line); }
static void JNICALL settings_changed(JNIEnv *E, jclass c) { front_android_settings_changed(); show_perf(); }
static jstring JNICALL perf_line(JNIEnv *E, jclass c) { char line[128]; dm_perf_line(line, sizeof line); return (*E)->NewStringUTF(E, line); }
static void shell_load(const char *settings) {   // through the activity's class loader: FindClass knows the system's classes only
    static const JNINativeMethod natives[] = {{"settingsChanged", "()V", (void *)settings_changed}, {"perfLine", "()Ljava/lang/String;", (void *)perf_line}};
    JNIEnv *E = g_act->env; jclass activity = (*E)->GetObjectClass(E, g_act->clazz), loader_class = (*E)->FindClass(E, "java/lang/ClassLoader");
    jobject loader = (*E)->CallObjectMethod(E, g_act->clazz, (*E)->GetMethodID(E, activity, "getClassLoader", "()Ljava/lang/ClassLoader;"));
    jmethodID load = (*E)->GetMethodID(E, loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jobject c = (*E)->CallObjectMethod(E, loader, load, (*E)->NewStringUTF(E, "io.github.iceorange_dev.dm.Shell"));
    if (threw("loadClass") || !c) die("the APK has no Shell class");
    g_shell = (*E)->NewGlobalRef(E, c); (*E)->RegisterNatives(E, g_shell, natives, 2);
    shell("start", "(Landroid/app/Activity;Ljava/lang/String;)V", g_act->clazz, (*E)->NewStringUTF(E, settings));
}
typedef struct { char title[64], text[1024]; } dialog;
static void dialog_show(void *arg) {
    dialog *d = arg; JNIEnv *E = g_act->env; jstring title = (*E)->NewStringUTF(E, d->title), text = (*E)->NewStringUTF(E, d->text);
    shell("dialog", "(Ljava/lang/String;Ljava/lang/String;)V", title, text); (*E)->DeleteLocalRef(E, title); (*E)->DeleteLocalRef(E, text); free(d);
}
void app_dialog(const char *title, const char *text) {
    LOG("app: %s: %s", title, text);
    dialog *d = malloc(sizeof *d); if (!d) return;
    snprintf(d->title, sizeof d->title, "%s", title); snprintf(d->text, sizeof d->text, "%s", text); app_main_post(dialog_show, d);
}
void app_panel_open(void) { shell("panel", "()V"); }
void app_bars_hide(void) { shell("hideBars", "()V"); }

// ---------- The start ----------
static void *host_main(void *unused) { char *argv[] = {"dmhost", NULL}; int rc = dm_main(1, argv); LOG("app: the game has ended (%d)", rc); _exit(rc); }
static void start_host(void *copied) {
    char why[512], text[1024]; pthread_t th; pthread_attr_t a;
    if (!copied) { app_dialog("Cannot start", "The game's data could not be copied out of the app (is the phone's storage full?). See boot.txt."); return; }
    if (!dm_romfs_validate(dm_cfg()->romfs, why, sizeof why)) {
        snprintf(text, sizeof text, "%s\n\nCopy the game's RomFS folder (your own dump) to\n%s\nand the console's fonts to\n%s\n(android/run.sh push-data does both), then start the game again.",
                 why, dm_cfg()->romfs, dm_cfg()->sysfont);
        app_dialog("Game data missing", text); return;
    }
    char apk[600]; shell_string("apk", apk, sizeof apk);
    if (!assets_product_out(g_act->assetManager, apk, g_product)) {
        app_dialog("Cannot start", "The game's code could not be copied out of the app. See boot.txt."); return;
    }
    pthread_attr_init(&a); pthread_attr_setstacksize(&a, 8u << 20); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &a, host_main, NULL)) die("cannot start the host's thread");
    pthread_attr_destroy(&a);
}
static uint64_t g_to_copy, g_copied;
static void show_progress(void *permille) { shell("progress", "(I)V", (jint)(intptr_t)permille); }
static void on_copied(size_t n) {
    uint64_t was = g_copied * 1000 / g_to_copy, now = (g_copied += n) * 1000 / g_to_copy;
    if (now != was && now < 1000) app_main_post(show_progress, (void *)(uintptr_t)now);
}
static void *copy_data(void *unused) {
    AAssetManager *am = g_act->assetManager;
    bool ok = assets_data_out(am, "romfs", dm_cfg()->romfs, on_copied) && assets_data_out(am, "sysfont", dm_cfg()->sysfont, on_copied);
    app_main_post(show_progress, (void *)1000); app_main_post(start_host, (void *)(uintptr_t)ok); return NULL;
}
static void folder(const char *setting, const char *base, const char *name, bool make) {   // a setting env.txt left open
    char path[700]; int n = snprintf(path, sizeof path, "%s/", base); snprintf(path + n, sizeof path - (size_t)n, "%s", name); setenv(setting, path, 0);
    for (char *s = make ? path + n : NULL; s; s = strchr(s + 1, '/')) { char c = *s; *s = 0; mkdir(path, 0700); *s = c; }
    if (make) mkdir(path, 0700);
}
static void log_open(void) {
    char now[600], before[600]; snprintf(now, sizeof now, "%s/boot.txt", g_external); snprintf(before, sizeof before, "%s/boot.previous.txt", g_external);
    rename(now, before);
    int fd = open(now, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (fd < 0) return;
    dup2(fd, 1); dup2(fd, 2); close(fd); setvbuf(stdout, NULL, _IOLBF, 0); logstamp_stderr();
}
static void boot(void) {
    char settings[600], env[600], tag[64]; snprintf(settings, sizeof settings, "%s/settings.txt", g_internal);
    snprintf(env, sizeof env, "%s/env.txt", g_external);
    shell_load(settings); app_bars_hide();
    settings_boot(settings, env, shell_screen(true), shell_screen(false));
    folder("DM_ROMFS", g_external, "RomFS", false); folder("DM_SYSFONT", g_external, "sysfont", false);
    folder("DM_SAVE", g_internal, "save", true); folder("DM_TEMP", g_internal, "temp", true); folder("DM_CACHE", g_internal, "../cache/cache_storage", true);
    folder("DM_VK_PCACHE", g_internal, "../cache/vk_pipeline_cache.bin", false); folder("DM_VK_SHADERS", g_product, "shaders.dmvk", false);
    setenv("DM_PRODUCT", g_product, 1);
    setenv("DM_AUDIO", "1", 0);
    shell_string("language", tag, sizeof tag); const char *language = dm_lang_pick(tag, dm_game.languages); if (language) setenv("DM_LANG", language, 0);
    chdir(g_external);   // relative paths in env.txt
    LOG("app: %s %s, device language %s, RomFS %s", dm_game.id, dm_game.version, tag, dm_cfg()->romfs);
    show_perf();
    g_to_copy = assets_data_missing(g_act->assetManager, "romfs", dm_cfg()->romfs) + assets_data_missing(g_act->assetManager, "sysfont", dm_cfg()->sysfont);
    if (!g_to_copy) { start_host((void *)1); return; }
    pthread_t th; show_progress(0); if (pthread_create(&th, NULL, copy_data, NULL)) die("cannot start copying the game's data");
    pthread_detach(th);
}
JNIEXPORT void ANativeActivity_onCreate(ANativeActivity *a, void *saved, size_t saved_size) {
    static bool started; g_act = a; front_android_install(a);
    ANativeActivity_setWindowFlags(a, AWINDOW_FLAG_KEEP_SCREEN_ON | AWINDOW_FLAG_FULLSCREEN, 0);
    if (started) return;   // (the activity made again: the host goes on)
    started = true;
    snprintf(g_external, sizeof g_external, "%s", a->externalDataPath ? a->externalDataPath : a->internalDataPath);
    snprintf(g_internal, sizeof g_internal, "%s", a->internalDataPath);
    snprintf(g_product, sizeof g_product, "%s/product", g_internal); mkdir(g_external, 0700); mkdir(g_internal, 0700); log_open();
    if (pipe2(g_queue, O_CLOEXEC | O_NONBLOCK)) die("no pipe for the main thread's work");
    ALooper_addFd(ALooper_forThread(), g_queue[0], ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, on_work, NULL);
    boot();
}
