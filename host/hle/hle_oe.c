// nn::oe: what the console tells an application about itself. A docked console with one player in front of it, whose only news is the focus.
#include "hle_local.h"

// ---------- Focus, set by the front end ----------
typedef enum { FOCUS_IN = 1, FOCUS_OUT = 2, FOCUS_BACKGROUND = 3 } focus_state;
enum { MESSAGE_FOCUS_CHANGED = 15 };
static _Atomic focus_state g_focus = FOCUS_IN;
static _Atomic uint64_t g_focus_since;

// The one notification there is: it says "look at the focus again", so one is enough however often the focus changed. Its event is set while it is
// there; both change under the lock, or a change between the two would leave a message with the event clear
static bool g_news;
static guest_event g_news_event;
static bool g_news_event_bound;
static pthread_mutex_t g_news_lock = PTHREAD_MUTEX_INITIALIZER;

int dm_focus_now(void) { return (int)atomic_load(&g_focus); }
uint64_t dm_focus_in_since(void) { return atomic_load(&g_focus_since); }
void dm_focus_set(int state) {
    if (state == FOCUS_IN) atomic_store(&g_focus_since, now_ns());
    if (atomic_exchange(&g_focus, (focus_state)state) == (focus_state)state) return;
    LOG("focus: %d (1 in, 2 out, 3 background)", state);
    HOLD(&g_news_lock);
    g_news = true;
    if (g_news_event_bound) hle_signal_system_event(&g_news_event);
}

HLE_FORCE("_ZN2nn2oe20GetCurrentFocusStateEv", "the front end's focus", int, oe_focus, void) { return dm_focus_now(); }
HLE_FORCE("_ZN2nn2oe25TryPopNotificationMessageEPj", "a focus change", unsigned, oe_pop_message, uint32_t *message) {
    HOLD(&g_news_lock);
    bool news = g_news;
    if (news) *message = MESSAGE_FOCUS_CHANGED;
    g_news = false;
    if (news && g_news_event_bound) ((void (*)(void *))sdk_symbol("_ZN2nn2os16ClearSystemEventEPNS0_15SystemEventTypeE"))(&g_news_event);
    return news;
}
HLE_FORCE("_ZN2nn2oe27GetNotificationMessageEventEv", "set while there is a message", void *, oe_message_event, void) {
    hle_bind_system_event(&g_news_event, 0);
    HOLD(&g_news_lock);
    g_news_event_bound = true;
    if (g_news) hle_signal_system_event(&g_news_event);
    return &g_news_event;
}

// ---------- Sections an exit must not cut: the game brackets its saves with one ----------
static _Atomic int g_exit_sections;
int dm_oe_exit_section(void) { return atomic_load(&g_exit_sections) > 0; }
HLE_FORCE("_ZN2nn2oe31EnterExitRequestHandlingSectionEv", "a quit waits", void, oe_enter_section, void) { atomic_fetch_add(&g_exit_sections, 1); }
HLE_FORCE("_ZN2nn2oe31LeaveExitRequestHandlingSectionEv", "a quit waits no more", void, oe_leave_section, void) { atomic_fetch_sub(&g_exit_sections, 1); }

// ---------- Facts ----------
HLE_FORCE("_ZN2nn2oe27GetDefaultDisplayResolutionEPiS1_", "docked", void, oe_display_size, int *w, int *h) { *w = 1920; *h = 1080; }
HLE_FORCE("_ZN2nn2oe38GetDefaultDisplayResolutionChangeEventEPNS_2os11SystemEventE", "never set", void, oe_display_event, void *event) {
    hle_bind_system_event(event, 0);
}
HLE_FORCE("_ZN2nn2oe38GetHealthWarningDisappearedSystemEventEv", "there is no health warning: set at once", void *, oe_health_event, void) {
    static guest_event event;
    hle_signal_system_event(&event);
    return &event;
}
HLE_FORCE("_ZN2nn2oe25GetProgramTotalActiveTimeEv", "since the start", int64_t, oe_active_time, void) { return (int64_t)guest_ns(); }
HLE_FORCE("_ZN2nn2oe18GetDesiredLanguageEv", "the player's choice", uint64_t, oe_language, void) {   // nn::settings::LanguageCode: 8 bytes in x0
    uint64_t code = 0;
    strncpy((char *)&code, dm_cfg()->language, sizeof code - 1);
    return code;
}
HLE_FORCE("_ZN2nn2oe17GetPseudoDeviceIdEPNS_4util4UuidE", "tells devices apart, online only", void, oe_device_id, uint8_t *uuid) {
    memcpy(uuid, "xbl\0SWNATIVE1001", 16);
}
HLE_FORCE("_ZN2nn6applet23GetAppletResourceUserIdEv", "an id; the audio renderer refuses 0", uint64_t, oe_applet_id, void) { return 0x80; }
