#ifndef IMTOOLS_X11_CLIPBOARD_H
#define IMTOOLS_X11_CLIPBOARD_H

#include "clipboard_process.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <stdint.h>
#include <time.h>

static int clipboard_x11_ignore(Display *display, XErrorEvent *error) { return (void)display, (void)error, 0; }

struct clipboard_x11_transfer {
  Window window;
  Atom property, type;
  size_t sent;
  time_t activity;
};

static time_t clipboard_x11_time(void) {
  struct timespec now = {0};
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec;
}

static void clipboard_x11_release(Display *d, struct clipboard_x11_transfer *items, int count, int i) {
  Window window = items[i].window;
  items[i].window = None;
  for (int j = 0; j < count; j++)
    if (items[j].window == window)
      return;
  XSelectInput(d, window, NoEventMask);
}

static void clipboard_x11_serve(int ready, const struct clipboard_payload *payload) {
  Display *d = XOpenDisplay(NULL);
  if (!d)
    return;
  long max_words = XMaxRequestSize(d);
  if (max_words <= 256)
    return;
  size_t chunk = (size_t)(max_words - 256) * 4;
  XSetErrorHandler(clipboard_x11_ignore);
  Window owner = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
  Atom clipboard = XInternAtom(d, "CLIPBOARD", False), targets = XInternAtom(d, "TARGETS", False);
  Atom timestamp = XInternAtom(d, "TIMESTAMP", False), incr = XInternAtom(d, "INCR", False);
  Atom text = XInternAtom(d, "TEXT", False), utf8 = XInternAtom(d, "UTF8_STRING", False);
  Atom offered[16] = {targets, timestamp};
  int count = 2;
  for (const char *const *mime = payload->types; *mime && count < (int)(sizeof offered / sizeof *offered); mime++)
    offered[count++] = XInternAtom(d, *mime, False);
  XSelectInput(d, owner, PropertyChangeMask);
  XChangeProperty(d, owner, timestamp, XA_INTEGER, 8, PropModeReplace, NULL, 0);
  XEvent e;
  XWindowEvent(d, owner, PropertyChangeMask, &e);
  unsigned long selection_time = e.xproperty.time;
  XSetSelectionOwner(d, clipboard, owner, selection_time);
  if (XGetSelectionOwner(d, clipboard) != owner)
    return;
  clipboard_started(ready);
  enum { TRANSFERS = 16, TIMEOUT = 30 };
  struct clipboard_x11_transfer items[TRANSFERS] = {0};
  int owned = 1;
  for (;;) {
    time_t now = clipboard_x11_time();
    int active = 0;
    for (int i = 0; i < TRANSFERS; i++) {
      if (items[i].window && now - items[i].activity >= TIMEOUT)
        clipboard_x11_release(d, items, TRANSFERS, i);
      active |= items[i].window != None;
    }
    if (!owned && !active)
      break;
    if (!XPending(d)) {
      struct pollfd fd = {ConnectionNumber(d), POLLIN, 0};
      int polled = poll(&fd, 1, active ? 1000 : -1);
      if (polled < 0 && errno != EINTR)
        break;
      if (polled <= 0)
        continue;
      if (!(fd.revents & POLLIN))
        break;
    }
    XNextEvent(d, &e);
    if (e.type == SelectionClear)
      owned = 0;
    else if (e.type == SelectionRequest) {
      const XSelectionRequestEvent *r = &e.xselectionrequest;
      Atom property = r->property ? r->property : r->target;
      Atom type = None;
      for (int i = 2; i < count; i++)
        if (r->target == offered[i])
          type = offered[i] == text ? utf8 : offered[i];
      if (r->target == targets)
        XChangeProperty(d, r->requestor, property, XA_ATOM, 32, PropModeReplace, (unsigned char *)offered, count);
      else if (r->target == timestamp)
        XChangeProperty(d, r->requestor, property, XA_INTEGER, 32, PropModeReplace, (unsigned char *)&selection_time,
                        1);
      else if (type && payload->size <= chunk)
        XChangeProperty(d, r->requestor, property, type, 8, PropModeReplace, payload->data, (int)payload->size);
      else if (type && payload->size <= UINT32_MAX) {
        int slot = -1;
        for (int i = 0; i < TRANSFERS; i++) {
          if (!items[i].window && slot < 0)
            slot = i;
          if (items[i].window == r->requestor && items[i].property == property) {
            slot = -1;
            break;
          }
        }
        if (slot >= 0) {
          unsigned long bytes = payload->size;
          items[slot] = (struct clipboard_x11_transfer){r->requestor, property, type, 0, clipboard_x11_time()};
          XSelectInput(d, r->requestor, PropertyChangeMask | StructureNotifyMask);
          XChangeProperty(d, r->requestor, property, incr, 32, PropModeReplace, (unsigned char *)&bytes, 1);
        } else
          property = None;
      } else
        property = None;
      XEvent reply = {.xselection = {.type = SelectionNotify,
                                     .display = d,
                                     .requestor = r->requestor,
                                     .selection = r->selection,
                                     .target = r->target,
                                     .property = property,
                                     .time = r->time}};
      XSendEvent(d, r->requestor, False, 0, &reply);
    } else if (e.type == PropertyNotify && e.xproperty.state == PropertyDelete) {
      for (int i = 0; i < TRANSFERS; i++) {
        struct clipboard_x11_transfer *t = &items[i];
        if (t->window != e.xproperty.window || t->property != e.xproperty.atom)
          continue;
        size_t bytes = payload->size - t->sent;
        if (bytes > chunk)
          bytes = chunk;
        XChangeProperty(d, t->window, t->property, t->type, 8, PropModeReplace, payload->data + t->sent, (int)bytes);
        t->sent += bytes;
        t->activity = clipboard_x11_time();
        if (!bytes)
          clipboard_x11_release(d, items, TRANSFERS, i);
        break;
      }
    } else if (e.type == DestroyNotify) {
      for (int i = 0; i < TRANSFERS; i++)
        if (items[i].window == e.xdestroywindow.window)
          items[i].window = None;
    }
    XFlush(d);
  }
  XCloseDisplay(d);
}

static inline int clipboard_x11(const unsigned char *data, size_t size, const char *const *types) {
  struct clipboard_payload payload = {data, size, types};
  return clipboard_start(clipboard_x11_serve, &payload);
}
#endif
