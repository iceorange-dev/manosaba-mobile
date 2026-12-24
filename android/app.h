// The parts of the Android app: app_android.c (start, dialogs), assets.c (what the APK carries), front_android.c (window, input, lifecycle), Shell.java
#pragma once
#include <android/asset_manager.h>
#include <android/native_activity.h>
#include <stdbool.h>
#include <stdint.h>

// app_android.c
void app_main_post(void (*fn)(void *), void *arg);         // fn(arg) on the main thread, where Java's calls belong
void app_dialog(const char *title, const char *text);      // any thread
void app_panel_open(void);                                 // the main thread, as the next two
void app_bars_hide(void);
// front_android.c
void front_android_install(ANativeActivity *a);            // the activity's callbacks
void front_android_settings_changed(void);
// assets.c
bool assets_product_out(AAssetManager *am, const char *apk, const char *dir);   // the game's code into dir, unless it is there from this very APK
uint64_t assets_data_missing(AAssetManager *am, const char *name, const char *dir);   // bytes of the game data `name` that dir does not hold; 0: none carried
bool assets_data_out(AAssetManager *am, const char *name, const char *dir, void (*copied)(size_t n));
