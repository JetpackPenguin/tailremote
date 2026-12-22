#include "tr_host_internal.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#ifdef TAILREMOTE_HAS_SDBUS
#include <systemd/sd-bus.h>
#include <systemd/sd-login.h>

struct tr_host_lock {
    tr_host_t *host;
    sd_bus *bus;
    sd_bus_slot *slot;
    char *path;
    int wake;
    pthread_t thread;
    bool started;
    atomic_bool stop;
};

static void set_locked(struct tr_host_lock *watch, bool locked) {
    tr_host_t *host = watch->host;
    tr_session_t *closed[TR_MAX_SESSIONS];
    int count = 0;
    pthread_mutex_lock(&host->mu);
    bool changed = host->session_locked != locked;
    host->session_locked = locked;
    if (locked) {
        for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
            tr_session_t *s = host->sessions[i];
            if (s && tr_host_detach_session_locked(host, s)) closed[count++] = s;
        }
    }
    tr_host_refresh_idle_inhibit_locked(host);
    bool wake = tr_host_update_idle_state_locked(host);
    pthread_mutex_unlock(&host->mu);
    if (changed) fprintf(stderr, "[logind] LockedHint=%s session=%s\n", locked ? "true" : "false", watch->path);
    for (int i = 0; i < count; ++i) tr_host_teardown_session_resources(closed[i]);
    if (count) tr_host_sync_sleep_inhibit(host);
    if (wake) tr_host_wake_reaper(host);
}

static void read_locked(struct tr_host_lock *watch) {
    int value = 0;
    int r = sd_bus_get_property_trivial(watch->bus, "org.freedesktop.login1", watch->path,
                                      "org.freedesktop.login1.Session", "LockedHint", NULL, 'b', &value);
    if (r >= 0) set_locked(watch, value != 0);
    else fprintf(stderr, "[logind] LockedHint Get: %s\n", strerror(-r));
}

static int properties_changed(sd_bus_message *m, void *data, sd_bus_error *error) {
    (void)error;
    struct tr_host_lock *watch = data;
    const char *iface = NULL, *key = NULL;
    if (sd_bus_message_read(m, "s", &iface) <= 0 ||
        strcmp(iface, "org.freedesktop.login1.Session") != 0) return 0;
    if (sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return 0;
    bool found = false;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        if (sd_bus_message_read(m, "s", &key) <= 0) return 0;
        if (strcmp(key, "LockedHint") == 0) {
            int value = 0;
            if (sd_bus_message_enter_container(m, 'v', "b") <= 0 ||
                sd_bus_message_read(m, "b", &value) <= 0) return 0;
            sd_bus_message_exit_container(m);
            set_locked(watch, value != 0);
            found = true;
        } else sd_bus_message_skip(m, "v");
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    if (!found && sd_bus_message_enter_container(m, 'a', "s") > 0) {
        while (sd_bus_message_read(m, "s", &key) > 0)
            if (strcmp(key, "LockedHint") == 0) read_locked(watch);
    }
    return 0;
}

static void *watch_main(void *data) {
    struct tr_host_lock *watch = data;
    while (!atomic_load(&watch->stop)) {
        int r;
        while ((r = sd_bus_process(watch->bus, NULL)) > 0 && !atomic_load(&watch->stop)) {}
        if (r < 0 || atomic_load(&watch->stop)) break;
        struct pollfd fds[] = {
            { .fd = sd_bus_get_fd(watch->bus), .events = (short)sd_bus_get_events(watch->bus) },
            { .fd = watch->wake, .events = POLLIN },
        };
        if (poll(fds, 2, -1) < 0 && errno != EINTR) break;
    }
    return NULL;
}
#endif

void tr_host_lock_stop(tr_host_t *host) {
#ifdef TAILREMOTE_HAS_SDBUS
    struct tr_host_lock *watch = host->lock_watch;
    if (!watch) return;
    atomic_store(&watch->stop, true);
    if (watch->started) {
        uint64_t one = 1;
        (void)write(watch->wake, &one, sizeof(one));
        pthread_join(watch->thread, NULL);
    }
    sd_bus_slot_unref(watch->slot);
    sd_bus_flush_close_unref(watch->bus);
    if (watch->wake >= 0) close(watch->wake);
    free(watch->path);
    free(watch);
    host->lock_watch = NULL;
#else
    (void)host;
#endif
}

#ifdef TAILREMOTE_HAS_SDBUS
static bool session_blocks_capture_on_lock(void) {
    sd_bus *user_bus = NULL;
    sd_bus_message *reply = NULL;
    int owned = 0;
    if (sd_bus_open_user(&user_bus) < 0) return false;
    int r = sd_bus_call_method(user_bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus", "NameHasOwner", NULL, &reply, "s",
        "org.gnome.Mutter.RemoteDesktop");
    if (r >= 0) (void)sd_bus_message_read(reply, "b", &owned);
    sd_bus_message_unref(reply);
    sd_bus_flush_close_unref(user_bus);
    return owned != 0;
}
#endif

void tr_host_lock_start(tr_host_t *host) {
#ifdef TAILREMOTE_HAS_SDBUS
    if (!session_blocks_capture_on_lock()) return;
    char *session = NULL, *type = NULL;
    if (sd_uid_get_display(getuid(), &session) < 0) return;
    bool graphical = sd_session_get_type(session, &type) >= 0 && strcmp(type, "wayland") == 0;
    free(type);
    if (!graphical) { free(session); return; }
    struct tr_host_lock *watch = calloc(1, sizeof(*watch));
    if (!watch) { free(session); return; }
    watch->host = host;
    watch->wake = -1;
    atomic_init(&watch->stop, false);
    host->lock_watch = watch;
    sd_bus_message *reply = NULL;
    const char *path = NULL;
    int r = sd_bus_open_system(&watch->bus);
    if (r >= 0) r = sd_bus_call_method(watch->bus, "org.freedesktop.login1",
        "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "GetSession",
        NULL, &reply, "s", session);
    free(session);
    if (r >= 0 && sd_bus_message_read(reply, "o", &path) > 0) watch->path = strdup(path);
    sd_bus_message_unref(reply);
    if (!watch->path) { tr_host_lock_stop(host); return; }
    r = sd_bus_match_signal(watch->bus, &watch->slot, "org.freedesktop.login1", watch->path,
        "org.freedesktop.DBus.Properties", "PropertiesChanged", properties_changed, watch);
    if (r < 0) { tr_host_lock_stop(host); return; }
    fprintf(stderr, "[logind] Watching LockedHint session=%s\n", watch->path);
    read_locked(watch);
    watch->wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (watch->wake < 0 || pthread_create(&watch->thread, NULL, watch_main, watch) != 0) {
        tr_host_lock_stop(host);
        return;
    }
    watch->started = true;
#else
    (void)host;
#endif
}
