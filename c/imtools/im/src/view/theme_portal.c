#include "theme_portal.h"

#if defined(__linux__)

#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#if defined(__ELF__)
#pragma weak dlopen
#pragma weak dlsym
#pragma weak dlclose
#endif

#define PORTAL_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define PORTAL_SETTINGS "org.freedesktop.portal.Settings"
#define APPEARANCE "org.freedesktop.appearance"

enum { SCHEME = 1, CONTRAST = 2, ACCENT = 4, MOTION = 8 };
enum { BUS_SESSION = 2, PROXY_DO_NOT_LOAD_PROPERTIES = 1, CALL_TIMEOUT_MS = 2000 };

typedef struct _GClosure GClosure;
typedef struct _GDBusProxy GDBusProxy;
typedef struct _GDBusConnection GDBusConnection;
typedef struct _GDBusInterfaceInfo GDBusInterfaceInfo;
typedef struct _GAsyncResult GAsyncResult;
typedef struct _GCancellable GCancellable;
typedef struct _GError GError;
typedef struct _GMainContext GMainContext;
typedef struct _GObject GObject;
typedef struct _GParamSpec GParamSpec;
typedef struct _GVariant GVariant;
typedef void (*Ready)(GObject *, GAsyncResult *, void *);

static struct {
  GMainContext *(*g_main_context_new)(void);
  void (*g_main_context_push_thread_default)(GMainContext *);
  void (*g_main_context_pop_thread_default)(GMainContext *);
  int (*g_main_context_iteration)(GMainContext *, int);
  int (*g_main_context_prepare)(GMainContext *, int *);
  int (*g_main_context_query)(GMainContext *, int, int *, struct pollfd *, int);
  int (*g_main_context_check)(GMainContext *, int, struct pollfd *, int);
  void (*g_main_context_dispatch)(GMainContext *);
  void (*g_dbus_proxy_new_for_bus)(int, int, GDBusInterfaceInfo *, const char *, const char *, const char *,
                                   GCancellable *, Ready, void *);
  GDBusProxy *(*g_dbus_proxy_new_for_bus_finish)(GAsyncResult *, GError **);
  GDBusConnection *(*g_dbus_proxy_get_connection)(GDBusProxy *);
  int (*g_dbus_connection_is_closed)(GDBusConnection *);
  void (*g_dbus_connection_set_exit_on_close)(GDBusConnection *, int);
  char *(*g_dbus_proxy_get_name_owner)(GDBusProxy *);
  void (*g_dbus_proxy_call)(GDBusProxy *, const char *, GVariant *, int, int, GCancellable *, Ready, void *);
  GVariant *(*g_dbus_proxy_call_finish)(GDBusProxy *, GAsyncResult *, GError **);
  unsigned long (*g_signal_connect_data)(void *, const char *, void (*)(void), void *, void (*)(void *, GClosure *),
                                         int);
  void (*g_variant_get)(GVariant *, const char *, ...);
  GVariant *(*g_variant_new)(const char *, ...);
  GVariant *(*g_variant_get_child_value)(GVariant *, size_t);
  GVariant *(*g_variant_lookup_value)(GVariant *, const char *, const void *);
  const char *(*g_variant_get_type_string)(GVariant *);
  uint32_t (*g_variant_get_uint32)(GVariant *);
  void (*g_variant_unref)(GVariant *);
  void (*g_object_unref)(void *);
  void (*g_free)(void *);
} gio;

static struct {
  GMainContext *context;
  GDBusProxy *proxy;
  unsigned generation, request_generation;
  int connecting, reading, retry, owner, changed, valid, dispatched;
  int scheme, contrast, reduced_motion;
  uint32_t accent;
} portal;

static int load_gio(void) {
#if defined(__ELF__)
  if (!dlopen || !dlsym || !dlclose)
    return 0;
#endif
  void *lib = dlopen("libgio-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
  if (!lib)
    return 0;
  _Static_assert(sizeof(void *) == sizeof(void (*)(void)), "dlsym pointer representation");
#define LOAD(name) (memcpy(&gio.name, &(void *){dlsym(lib, #name)}, sizeof gio.name), gio.name != NULL)
  if (LOAD(g_main_context_new) && LOAD(g_main_context_push_thread_default) && LOAD(g_main_context_pop_thread_default) &&
      LOAD(g_main_context_iteration) && LOAD(g_main_context_prepare) && LOAD(g_main_context_query) &&
      LOAD(g_main_context_check) && LOAD(g_main_context_dispatch) && LOAD(g_dbus_proxy_new_for_bus) &&
      LOAD(g_dbus_proxy_new_for_bus_finish) && LOAD(g_dbus_proxy_get_connection) && LOAD(g_dbus_connection_is_closed) &&
      LOAD(g_dbus_connection_set_exit_on_close) && LOAD(g_dbus_proxy_get_name_owner) && LOAD(g_dbus_proxy_call) &&
      LOAD(g_dbus_proxy_call_finish) && LOAD(g_signal_connect_data) && LOAD(g_variant_get) && LOAD(g_variant_new) &&
      LOAD(g_variant_get_child_value) && LOAD(g_variant_lookup_value) && LOAD(g_variant_get_type_string) &&
      LOAD(g_variant_get_uint32) && LOAD(g_variant_unref) && LOAD(g_object_unref) && LOAD(g_free))
    return 1;
#undef LOAD
  dlclose(lib);
  return 0;
}

int view_theme_portal_changed(void) {
  int changed = portal.dispatched;
  portal.dispatched = 0;
  return changed;
}

int view_theme_wait(struct pollfd *fds, int count, int timeout) {
  GMainContext *context = portal.context;
  if (!context)
    return poll(fds, count, timeout);
  struct pollfd local[16], *all = local;
  int capacity = sizeof local / sizeof *local, priority, delay, n;
  gio.g_main_context_push_thread_default(context);
  gio.g_main_context_prepare(context, &priority);
  for (;;) {
    int available = capacity > count ? capacity - count : 0;
    n = gio.g_main_context_query(context, priority, &delay, available ? all + count : NULL, available);
    if (n <= capacity - count)
      break;
    if (all != local)
      free(all);
    capacity = count + n;
    all = malloc((size_t)capacity * sizeof *all);
    if (!all) {
      gio.g_main_context_pop_thread_default(context);
      return poll(fds, count, timeout);
    }
  }
  memcpy(all, fds, (size_t)count * sizeof *fds);
  if (delay >= 0 && (timeout < 0 || delay < timeout))
    timeout = delay;
  int ready = poll(all, count + n, timeout), error = errno;
  if (ready >= 0) {
    if (gio.g_main_context_check(context, priority, all + count, n)) {
      gio.g_main_context_dispatch(context);
      portal.dispatched = 1;
    }
    ready = 0;
    for (int i = 0; i < count; i++) {
      fds[i].revents = all[i].revents;
      ready += fds[i].revents != 0;
    }
  }
  if (all != local)
    free(all);
  gio.g_main_context_pop_thread_default(context);
  if (ready < 0)
    errno = error;
  return ready;
}

static int setting_id(const char *key) {
  if (!strcmp(key, "color-scheme"))
    return SCHEME;
  if (!strcmp(key, "contrast"))
    return CONTRAST;
  if (!strcmp(key, "accent-color"))
    return ACCENT;
  if (!strcmp(key, "reduced-motion"))
    return MOTION;
  return 0;
}

static void update(int bit, GVariant *value) {
  portal.valid &= ~bit;
  if (!value)
    return;
  const char *type = gio.g_variant_get_type_string(value);
  if (bit == ACCENT) {
    double r, g, b;
    if (strcmp(type, "(ddd)"))
      return;
    gio.g_variant_get(value, "(ddd)", &r, &g, &b);
    if (!(r >= 0 && r <= 1 && g >= 0 && g <= 1 && b >= 0 && b <= 1))
      return;
    portal.accent = (uint32_t)(r * 255 + .5) << 16 | (uint32_t)(g * 255 + .5) << 8 | (uint32_t)(b * 255 + .5);
  } else {
    if (strcmp(type, "u"))
      return;
    uint32_t n = gio.g_variant_get_uint32(value);
    if (bit == SCHEME)
      portal.scheme = n <= 2 ? (int)n : 0;
    else if (bit == MOTION)
      portal.reduced_motion = n == 1;
    else
      portal.contrast = n == 1;
  }
  portal.valid |= bit;
}

static void setting_changed(GDBusProxy *proxy, const char *sender, const char *name, GVariant *parameters, void *data) {
  (void)proxy;
  (void)sender;
  (void)data;
  if (strcmp(name, "SettingChanged") || strcmp(gio.g_variant_get_type_string(parameters), "(ssv)"))
    return;
  const char *space, *key;
  GVariant *value;
  gio.g_variant_get(parameters, "(&s&sv)", &space, &key, &value);
  int bit = setting_id(key);
  if (portal.owner && bit && !strcmp(space, APPEARANCE)) {
    portal.changed |= bit;
    update(bit, value);
  }
  gio.g_variant_unref(value);
}

static void reset_values(void) {
  portal.generation++;
  portal.valid = portal.changed = 0;
}

static void owner_changed(GDBusProxy *proxy, GParamSpec *property, void *data) {
  (void)property;
  (void)data;
  char *owner = gio.g_dbus_proxy_get_name_owner(proxy);
  reset_values();
  portal.owner = owner != NULL;
  portal.retry = 0;
  gio.g_free(owner);
}

static void update_dictionary(GVariant *settings) {
  static const char *const keys[] = {"color-scheme", "contrast", "accent-color", "reduced-motion"};
  for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
    int bit = setting_id(keys[i]);
    // A settings signal received after the request takes precedence over the snapshot.
    if (portal.changed & bit)
      continue;
    GVariant *value = settings ? gio.g_variant_lookup_value(settings, keys[i], NULL) : NULL;
    update(bit, value);
    if (value)
      gio.g_variant_unref(value);
  }
}

static void read_finished(GObject *source, GAsyncResult *result, void *data) {
  (void)data;
  GVariant *reply = gio.g_dbus_proxy_call_finish((GDBusProxy *)source, result, NULL);
  portal.reading = 0;
  // Ignore the snapshot if the portal owner changed while ReadAll was pending.
  if (portal.request_generation == portal.generation) {
    if (reply && !strcmp(gio.g_variant_get_type_string(reply), "(a{sa{sv}})")) {
      GVariant *all = gio.g_variant_get_child_value(reply, 0);
      GVariant *settings = gio.g_variant_lookup_value(all, APPEARANCE, NULL);
      update_dictionary(settings);
      if (settings)
        gio.g_variant_unref(settings);
      gio.g_variant_unref(all);
      portal.retry = -1;
    } else
      portal.retry = 3;
  }
  if (reply)
    gio.g_variant_unref(reply);
}

static void connect_finished(GObject *source, GAsyncResult *result, void *data) {
  (void)source;
  (void)data;
  portal.connecting = 0;
  portal.proxy = gio.g_dbus_proxy_new_for_bus_finish(result, NULL);
  if (!portal.proxy) {
    portal.retry = 3;
    return;
  }
  gio.g_dbus_connection_set_exit_on_close(gio.g_dbus_proxy_get_connection(portal.proxy), 0);
  gio.g_signal_connect_data(portal.proxy, "notify::g-name-owner", (void (*)(void))owner_changed, NULL, NULL, 0);
  gio.g_signal_connect_data(portal.proxy, "g-signal", (void (*)(void))setting_changed, NULL, NULL, 0);
  owner_changed(portal.proxy, NULL, NULL);
}

void view_theme_portal_read(int *scheme, int *contrast, uint32_t *accent, int *reduced_motion) {
  static int attempted;
  if (!attempted) {
    attempted = 1;
    if (load_gio())
      portal.context = gio.g_main_context_new();
  }
  if (!portal.context)
    return;

  // Keep D-Bus callbacks on the viewer thread without dispatching unrelated GTK work.
  gio.g_main_context_push_thread_default(portal.context);
  for (int i = 0; i < 16 && gio.g_main_context_iteration(portal.context, 0); i++) {
  }

  if (portal.proxy && gio.g_dbus_connection_is_closed(gio.g_dbus_proxy_get_connection(portal.proxy))) {
    gio.g_object_unref(portal.proxy);
    portal.proxy = NULL;
    portal.owner = portal.retry = 0;
    reset_values();
  }
  if (portal.retry > 0)
    portal.retry--;
  else if (!portal.proxy && !portal.connecting && !portal.reading) {
    portal.connecting = 1;
    gio.g_dbus_proxy_new_for_bus(BUS_SESSION, PROXY_DO_NOT_LOAD_PROPERTIES, NULL, PORTAL_NAME, PORTAL_PATH,
                                 PORTAL_SETTINGS, NULL, connect_finished, NULL);
  } else if (portal.owner && !portal.reading && !portal.retry) {
    const char *const namespaces[] = {APPEARANCE, NULL};
    portal.reading = 1;
    portal.changed = 0;
    portal.request_generation = portal.generation;
    gio.g_dbus_proxy_call(portal.proxy, "ReadAll", gio.g_variant_new("(^as)", namespaces), 0, CALL_TIMEOUT_MS, NULL,
                          read_finished, NULL);
  }
  gio.g_main_context_pop_thread_default(portal.context);

  if (portal.valid & SCHEME)
    *scheme = portal.scheme;
  if (portal.valid & CONTRAST)
    *contrast = portal.contrast;
  if (portal.valid & ACCENT)
    *accent = portal.accent;
  if (portal.valid & MOTION)
    *reduced_motion = portal.reduced_motion;
}

#else

#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
#include <poll.h>
int view_theme_wait(struct pollfd *fds, int count, int timeout) { return poll(fds, count, timeout); }
#endif

int view_theme_portal_changed(void) { return 0; }

void view_theme_portal_read(int *scheme, int *contrast, uint32_t *accent, int *reduced_motion) {
  (void)scheme;
  (void)contrast;
  (void)accent;
  (void)reduced_motion;
}

#endif
