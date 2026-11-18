#if defined(__linux__) && defined(HAVE_DBUS) && defined(HAVE_GSTREAMER)
#define _GNU_SOURCE
#include "record_portal.h"

#include <dbus/dbus.h>
#include <gst/gst.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DESKTOP "org.freedesktop.portal.Desktop"
#define DESKTOP_PATH "/org/freedesktop/portal/desktop"
#define SCREENCAST "org.freedesktop.portal.ScreenCast"
#define REQUEST "org.freedesktop.portal.Request"
#define SESSION "org.freedesktop.portal.Session"

typedef struct {
  DBusConnection *bus;
  const RecordOptions *opts;
  char *owner, *session;
  uint32_t modes;
} Portal;

typedef struct {
  uint32_t node;
  uint64_t serial;
  Box logical;
  bool has_position, has_size;
} Stream;

static int portal_error(const char *message) {
  fprintf(stderr, "pst: %s\n", message);
  return 1;
}

static bool property(DBusMessageIter *dict, const char *key, DBusMessageIter *value) {
  DBusMessageIter entry;
  for (; dbus_message_iter_get_arg_type(dict) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(dict)) {
    const char *name;
    dbus_message_iter_recurse(dict, &entry);
    dbus_message_iter_get_basic(&entry, &name);
    if (!strcmp(name, key)) {
      dbus_message_iter_next(&entry);
      dbus_message_iter_recurse(&entry, value);
      return true;
    }
  }
  return false;
}

static bool result_property(DBusMessage *message, const char *key, DBusMessageIter *value) {
  DBusMessageIter top, dict;
  dbus_message_iter_init(message, &top);
  dbus_message_iter_next(&top);
  dbus_message_iter_recurse(&top, &dict);
  return property(&dict, key, value);
}

static bool get_uint(DBusMessageIter dict, const char *key, uint32_t *value) {
  DBusMessageIter item;
  if (!property(&dict, key, &item) || dbus_message_iter_get_arg_type(&item) != DBUS_TYPE_UINT32)
    return false;
  dbus_message_iter_get_basic(&item, value);
  return true;
}

static bool get_pair(DBusMessageIter dict, const char *key, int *first, int *second) {
  DBusMessageIter item, pair;
  if (!property(&dict, key, &item) || dbus_message_iter_get_arg_type(&item) != DBUS_TYPE_STRUCT)
    return false;
  dbus_message_iter_recurse(&item, &pair);
  if (dbus_message_iter_get_arg_type(&pair) != DBUS_TYPE_INT32)
    return false;
  dbus_int32_t a, b;
  dbus_message_iter_get_basic(&pair, &a);
  dbus_message_iter_next(&pair);
  if (dbus_message_iter_get_arg_type(&pair) != DBUS_TYPE_INT32)
    return false;
  dbus_message_iter_get_basic(&pair, &b);
  *first = a;
  *second = b;
  return true;
}

static void close_object(Portal *p, const char *path, const char *interface) {
  DBusMessage *call = dbus_message_new_method_call(p->owner, path, interface, "Close");
  if (!call)
    return;
  dbus_message_set_no_reply(call, TRUE);
  dbus_connection_send(p->bus, call, NULL);
  dbus_connection_flush(p->bus);
  dbus_message_unref(call);
}

static bool portal_available(Portal *p) {
  DBusMessage *call = dbus_message_new_method_call(DESKTOP, DESKTOP_PATH, DBUS_INTERFACE_PROPERTIES, "GetAll");
  if (!call)
    return false;
  const char *interface = SCREENCAST;
  DBusMessage *reply = dbus_message_append_args(call, DBUS_TYPE_STRING, &interface, DBUS_TYPE_INVALID)
                           ? dbus_connection_send_with_reply_and_block(p->bus, call, 5000, NULL)
                           : NULL;
  dbus_message_unref(call);
  if (!reply)
    return false;
  bool ok = false;
  if (dbus_message_has_signature(reply, "a{sv}")) {
    DBusMessageIter head, dict;
    uint32_t types = 0;
    dbus_message_iter_init(reply, &head);
    dbus_message_iter_recurse(&head, &dict);
    get_uint(dict, "AvailableSourceTypes", &types);
    p->modes = 1;
    get_uint(dict, "AvailableCursorModes", &p->modes);
    const char *owner = dbus_message_get_sender(reply);
    if ((types & 1) && owner && owner[0] == ':')
      p->owner = strdup(owner);
    if (p->owner) {
      char *rule = NULL;
      if (asprintf(&rule, "type='signal',sender='%s',path_namespace='/org/freedesktop/portal/desktop'", p->owner) >=
          0) {
        DBusError error = DBUS_ERROR_INIT;
        dbus_bus_add_match(p->bus, rule, &error);
        ok = !dbus_error_is_set(&error);
        dbus_error_free(&error);
        free(rule);
      }
    }
  }
  dbus_message_unref(reply);
  return ok;
}

static bool append_property(DBusMessageIter *dict, const char *key, int type, const void *value) {
  DBusMessageIter entry, variant;
  return dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry) &&
         dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key) &&
         dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, (char[]){type, 0}, &variant) &&
         dbus_message_iter_append_basic(&variant, type, value) && dbus_message_iter_close_container(&entry, &variant) &&
         dbus_message_iter_close_container(dict, &entry);
}

enum Stage { CREATE, SELECT, START, OPEN };

static DBusMessage *portal_call(Portal *p, enum Stage stage) {
  static const char *const methods[] = {"CreateSession", "SelectSources", "Start", "OpenPipeWireRemote"};
  static const char *const tokens[] = {"create", "select", "start"};
  const char *session_token = "pst", *parent = "";
  DBusMessage *call = dbus_message_new_method_call(p->owner, DESKTOP_PATH, SCREENCAST, methods[stage]);
  if (!call)
    return NULL;
  DBusMessageIter iter, args;
  dbus_message_iter_init_append(call, &iter);
  bool ok = (stage == CREATE || dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &p->session)) &&
            (stage != START || dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &parent)) &&
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &args);
  if (ok && stage != OPEN)
    ok = append_property(&args, "handle_token", DBUS_TYPE_STRING, &tokens[stage]);
  if (ok && stage == CREATE)
    ok = append_property(&args, "session_handle_token", DBUS_TYPE_STRING, &session_token);
  if (ok && stage == SELECT) {
    uint32_t types = 1, mode = p->opts->cursor ? 2 : 1;
    ok = append_property(&args, "types", DBUS_TYPE_UINT32, &types);
    if (ok && mode != 1)
      ok = append_property(&args, "cursor_mode", DBUS_TYPE_UINT32, &mode);
  }
  DBusMessage *reply = NULL, *response = NULL;
  if (ok && dbus_message_iter_close_container(&iter, &args))
    reply = dbus_connection_send_with_reply_and_block(p->bus, call, 5000, NULL);
  dbus_message_unref(call);
  if (!reply)
    return NULL;
  if (!dbus_message_has_sender(reply, p->owner))
    goto done;
  if (stage == OPEN)
    return reply;
  const char *path;
  if (!dbus_message_get_args(reply, NULL, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID))
    goto done;
  gint64 deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;
  while (!p->opts->stopped() && (stage != CREATE || g_get_monotonic_time() < deadline) &&
         dbus_connection_read_write(p->bus, 50)) {
    for (DBusMessage *msg; (msg = dbus_connection_pop_message(p->bus)); dbus_message_unref(msg))
      if (dbus_message_is_signal(msg, REQUEST, "Response") && dbus_message_has_sender(msg, p->owner) &&
          dbus_message_has_path(msg, path) && dbus_message_has_signature(msg, "ua{sv}")) {
        response = msg;
        goto done;
      }
  }
  close_object(p, path, REQUEST);
done:
  dbus_message_unref(reply);
  return response;
}

static bool successful(DBusMessage *response) {
  DBusMessageIter it;
  uint32_t code;
  dbus_message_iter_init(response, &it);
  dbus_message_iter_get_basic(&it, &code);
  if (code)
    portal_error(code == 1 ? "screen sharing cancelled" : "the desktop portal could not start screen sharing");
  return !code;
}

static char *get_session(DBusMessage *response) {
  DBusMessageIter session;
  if (!result_property(response, "session_handle", &session))
    return NULL;
  int type = dbus_message_iter_get_arg_type(&session);
  if (type != DBUS_TYPE_STRING && type != DBUS_TYPE_OBJECT_PATH)
    return NULL;
  const char *path;
  dbus_message_iter_get_basic(&session, &path);
  return dbus_validate_path(path, NULL) ? strdup(path) : NULL;
}

static bool get_stream(DBusMessage *response, Stream *stream) {
  DBusMessageIter items, list, entry, dict;
  if (!result_property(response, "streams", &items) || dbus_message_iter_get_arg_type(&items) != DBUS_TYPE_ARRAY)
    return false;
  dbus_message_iter_recurse(&items, &list);
  if (dbus_message_iter_get_arg_type(&list) != DBUS_TYPE_STRUCT)
    return false;
  dbus_message_iter_recurse(&list, &entry);
  if (dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_UINT32)
    return false;
  dbus_message_iter_get_basic(&entry, &stream->node);
  dbus_message_iter_next(&entry);
  if (dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_ARRAY)
    return false;
  dbus_message_iter_recurse(&entry, &dict);
  DBusMessageIter serial;
  if (property(&dict, "pipewire-serial", &serial) && dbus_message_iter_get_arg_type(&serial) == DBUS_TYPE_UINT64)
    dbus_message_iter_get_basic(&serial, &stream->serial);
  dbus_message_iter_recurse(&entry, &dict);
  stream->has_position = get_pair(dict, "position", &stream->logical.x, &stream->logical.y);
  stream->has_size = get_pair(dict, "size", &stream->logical.w, &stream->logical.h) && !empty(stream->logical);
  return true;
}

static bool portal_closed(Portal *p) {
  if (!dbus_connection_read_write(p->bus, 0))
    return true;
  for (DBusMessage *msg; (msg = dbus_connection_pop_message(p->bus));) {
    bool closed = dbus_message_is_signal(msg, SESSION, "Closed") && dbus_message_has_sender(msg, p->owner) &&
                  dbus_message_has_path(msg, p->session);
    dbus_message_unref(msg);
    if (closed)
      return true;
  }
  return false;
}

typedef struct {
  GstElement *crop, *pad;
  Box logical, region;
  gint encoded;
} Video;

static GstPadProbeReturn adjust_video(GstPad *pad, GstPadProbeInfo *probe, gpointer userdata) {
  (void)pad;
  Video *v = userdata;
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT(probe);
  if (GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  GstCaps *caps;
  gst_event_parse_caps(event, &caps);
  const GstStructure *format = gst_caps_get_structure(caps, 0);
  int w, h;
  if (!gst_structure_get_int(format, "width", &w) || !gst_structure_get_int(format, "height", &h))
    return GST_PAD_PROBE_OK;
  int left = 0, top = 0, right = w, bottom = h;
  if (!empty(v->region)) {
    int64_t x = (int64_t)v->region.x - v->logical.x, y = (int64_t)v->region.y - v->logical.y;
    left = x * w / v->logical.w;
    top = y * h / v->logical.h;
    right = ((x + v->region.w) * w + v->logical.w - 1) / v->logical.w;
    bottom = ((y + v->region.h) * h + v->logical.h - 1) / v->logical.h;
  }
  g_object_set(v->crop, "left", left, "top", top, "right", w - right, "bottom", h - bottom, NULL);
  g_object_set(v->pad, "right", -((right - left) % 2), "bottom", -((bottom - top) % 2), NULL);
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn encoded_frame(GstPad *pad, GstPadProbeInfo *probe, gpointer userdata) {
  (void)pad;
  (void)probe;
  Video *v = userdata;
  g_atomic_int_set(&v->encoded, 1);
  return GST_PAD_PROBE_REMOVE;
}

static int run_pipeline(Portal *p, GstElement *pipeline, GstElement *source, Video *video) {
  GstBus *bus = gst_element_get_bus(pipeline);
  gint64 deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;
  bool started = false, finalizing = false, got_eos = false;
  GstStateChangeReturn state = gst_element_set_state(pipeline, GST_STATE_PLAYING);
  while (state != GST_STATE_CHANGE_FAILURE) {
    GstMessage *msg = gst_bus_timed_pop_filtered(bus, 50 * GST_MSECOND, GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
    if (msg) {
      got_eos = GST_MESSAGE_TYPE(msg) == GST_MESSAGE_EOS;
      if (!got_eos) {
        GError *error = NULL;
        gst_message_parse_error(msg, &error, NULL);
        if (error) {
          portal_error(error->message);
          g_error_free(error);
        }
      }
      gst_message_unref(msg);
      break;
    }
    if (!started && g_atomic_int_get(&video->encoded)) {
      p->opts->started();
      started = true;
    }
    if (!finalizing && (p->opts->stopped() || portal_closed(p))) {
      if (!started || !gst_element_send_event(source, gst_event_new_eos()))
        break;
      finalizing = true;
      deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    }
    if ((!started || finalizing) && g_get_monotonic_time() >= deadline)
      break;
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(bus);
  return got_eos && g_atomic_int_get(&video->encoded) ? 0 : portal_error("PipeWire recording did not complete");
}

enum { SOURCE, QUEUE, TO_BGRA, RAW, CROP, PAD, TO_I420, VIDEORATE, RATE, ENCODE, MUX, SINK };
static const char *const factories[] = {
    [SOURCE] = "pipewiresrc", [QUEUE] = "queue",    [TO_BGRA] = "videoconvert", [RAW] = "capsfilter",
    [CROP] = "videocrop",     [PAD] = "videobox",   [TO_I420] = "videoconvert", [VIDEORATE] = "videorate",
    [RATE] = "capsfilter",    [ENCODE] = "x264enc", [MUX] = "mp4mux",           [SINK] = "filesink",
};

static bool gst_available(void) {
  if (!gst_init_check(NULL, NULL, NULL))
    return false;
  for (size_t i = 0; i < G_N_ELEMENTS(factories); i++) {
    GstElementFactory *factory = gst_element_factory_find(factories[i]);
    if (!factory)
      return false;
    gst_object_unref(factory);
  }
  return true;
}

static int record_stream(Portal *p, Stream stream, int fd) {
  const RecordOptions *opt = p->opts;
  Box r = opt->region, box = stream.logical;
  if (!empty(r)) {
    if (!stream.has_position || !stream.has_size)
      return portal_error("the ScreenCast portal did not report the selected monitor's geometry");
    if ((opt->display >= 0 && !same(r, box)) || r.x < box.x || r.y < box.y ||
        (int64_t)r.x + r.w > (int64_t)box.x + box.w || (int64_t)r.y + r.h > (int64_t)box.y + box.h)
      return portal_error("choose the requested monitor containing the entire recording area");
  }
  GstElement *pipeline = gst_pipeline_new("pst-record"), *e[G_N_ELEMENTS(factories)] = {0};
  if (!pipeline)
    return portal_error("cannot create a recording pipeline");
  int status = 1;
  for (size_t i = 0; i < G_N_ELEMENTS(factories); i++) {
    e[i] = gst_element_factory_make(factories[i], NULL);
    if (!e[i]) {
      portal_error("cannot load a GStreamer recording element");
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline), e[i]);
  }
  // Keep queued and retained frames from starving the screen stream of PipeWire buffers.
  g_object_set(e[SOURCE], "fd", fd, "keepalive-time", 100, "min-buffers", 4, "max-buffers", 8, "always-copy", TRUE,
               "client-name", "pst", NULL);
  GObjectClass *source_class = G_OBJECT_GET_CLASS(e[SOURCE]);
  if (g_object_class_find_property(source_class, "provide-clock"))
    g_object_set(e[SOURCE], "provide-clock", FALSE, NULL);
  if (g_object_class_find_property(source_class, "on-disconnect"))
    gst_util_set_object_arg(G_OBJECT(e[SOURCE]), "on-disconnect", "eos");
  char id[32];
  if (stream.serial && g_object_class_find_property(source_class, "target-object")) {
    snprintf(id, sizeof id, "%" PRIu64, stream.serial);
    g_object_set(e[SOURCE], "target-object", id, NULL);
  } else {
    snprintf(id, sizeof id, "%" PRIu32, stream.node);
    g_object_set(e[SOURCE], "path", id, NULL);
  }
  GstCaps *caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "BGRA", NULL);
  g_object_set(e[RAW], "caps", caps, NULL);
  gst_caps_unref(caps);
  caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "I420", "framerate", GST_TYPE_FRACTION, opt->fps,
                             1, NULL);
  g_object_set(e[RATE], "caps", caps, NULL);
  gst_caps_unref(caps);
  gst_util_set_object_arg(G_OBJECT(e[ENCODE]), "speed-preset", "ultrafast");
  gst_util_set_object_arg(G_OBJECT(e[ENCODE]), "tune", "zerolatency");
  gst_util_set_object_arg(G_OBJECT(e[ENCODE]), "pass", "qual");
  g_object_set(e[ENCODE], "quantizer", 23u, "key-int-max", (guint)(2 * opt->fps), NULL);
  g_object_set(e[SINK], "location", opt->path, "sync", FALSE, NULL);
  for (size_t i = 1; i < G_N_ELEMENTS(factories); i++)
    if (!gst_element_link(e[i - 1], e[i])) {
      portal_error("cannot link the GStreamer recording pipeline");
      goto done;
    }
  Video video = {.crop = e[CROP], .pad = e[PAD], .logical = box, .region = r};
  GstPad *pad = gst_element_get_static_pad(e[RAW], "src");
  gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, adjust_video, &video, NULL);
  gst_object_unref(pad);
  pad = gst_element_get_static_pad(e[ENCODE], "src");
  gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, encoded_frame, &video, NULL);
  gst_object_unref(pad);
  status = run_pipeline(p, pipeline, e[SOURCE], &video);
done:
  gst_object_unref(pipeline);
  return status;
}

int pst_record_portal(const RecordOptions *opts) {
  if (opts->stopped())
    return portal_error("recording stopped before screen sharing started");
  if (!gst_available())
    return PORTAL_UNAVAILABLE;
  Portal p = {.bus = dbus_bus_get_private(DBUS_BUS_SESSION, NULL), .opts = opts};
  if (!p.bus)
    return PORTAL_UNAVAILABLE;
  dbus_connection_set_exit_on_disconnect(p.bus, FALSE);
  DBusMessage *response = NULL;
  int result = PORTAL_UNAVAILABLE, fd = -1;
  Stream stream = {0};
  if (!portal_available(&p) || !(p.modes & (opts->cursor ? 2 : 1)))
    goto done;
  for (enum Stage i = CREATE; i <= START; i++) {
    response = portal_call(&p, i);
    if (!response) {
      result = portal_error(opts->stopped() ? "recording stopped before screen sharing started"
                                            : "the ScreenCast portal did not respond");
      goto done;
    }
    result = 1;
    if (!successful(response))
      goto done;
    if (i == CREATE && !(p.session = get_session(response))) {
      portal_error("the ScreenCast portal did not provide a session");
      goto done;
    }
    if (i == START && !get_stream(response, &stream)) {
      portal_error("the ScreenCast portal did not provide a PipeWire stream");
      goto done;
    }
    dbus_message_unref(response);
    response = NULL;
  }
  response = portal_call(&p, OPEN);
  if (!response || !dbus_message_get_args(response, NULL, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_INVALID) || fd < 0) {
    result = portal_error("cannot open the PipeWire recording stream");
    goto done;
  }
  result = record_stream(&p, stream, fd);
done:
  if (fd >= 0)
    close(fd);
  if (response)
    dbus_message_unref(response);
  if (p.session)
    close_object(&p, p.session, SESSION);
  free(p.session);
  free(p.owner);
  dbus_connection_close(p.bus);
  dbus_connection_unref(p.bus);
  return result;
}
#endif
