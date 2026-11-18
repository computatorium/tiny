#ifndef IM_WIN32_WINTAB_H
#define IM_WIN32_WINTAB_H

#include <stdint.h>

enum {
  WT_PACKET = 0x7ff0,
  WT_CTXCLOSE = 0x7ff2,
  WT_CTXOVERLAP = 0x7ff4,
  WT_PROXIMITY = 0x7ff5,
  WT_INFOCHANGE = 0x7ff6,
  WT_SYSTEM_CONTEXT = 4,
  WT_DEVICES = 100,
  WT_CURSORS = 200,
  WT_NORMAL_PRESSURE = 15,
  WT_CURSOR_BUTTON_MAP = 7,
  WT_CURSOR_PRESSURE_BUTTON = 9,
  WT_MESSAGES = 4,
  WT_PACKET_FIELDS = 0x0002 | 0x0004 | 0x0020 | 0x0040 | 0x0080 | 0x0100 | 0x0400,
};
typedef struct {
  char name[40];
  uint32_t options, status, locks, message_base, device, packet_rate;
  uint32_t packet_data, packet_mode, move_mask, button_down_mask, button_up_mask;
  int32_t input_origin[3], input_extent[3], output_origin[3], output_extent[3];
  uint32_t sensitivity[3];
  int32_t system_mode, system_x, system_y, system_width, system_height;
  uint32_t system_sensitivity_x, system_sensitivity_y;
} wintab_context;
typedef struct {
  int32_t min, max;
  uint32_t units, resolution;
} wintab_axis;
typedef struct {
  uint32_t status, time, cursor, buttons;
  int32_t x, y;
  uint32_t pressure;
} wintab_packet;
typedef struct {
  wintab_packet packets[32];
  unsigned count;
} wintab_contact;

_Static_assert(sizeof(wintab_context) == 172, "Wintab LOGCONTEXTA layout");
_Static_assert(sizeof(wintab_axis) == 16, "Wintab AXIS layout");
_Static_assert(sizeof(wintab_packet) == 28, "Wintab PACKET layout");

static inline double wintab_pressure(wintab_axis axis, uint32_t value) {
  if (axis.max <= axis.min)
    return -1;
  if (value >= (double)axis.max)
    return 1;
  if (value <= (double)axis.min)
    return 0;
  return (value - (double)axis.min) / (axis.max - (double)axis.min);
}

static inline int wintab_tip_down(wintab_packet packet, uint32_t tip_mask) {
  return (packet.buttons & tip_mask) != 0 && !(packet.status & 1);
}

static inline int wintab_matches_mouse(wintab_packet packet, uint32_t time, int32_t x, int32_t y) {
  int32_t dt = (int32_t)(packet.time - time);
  int64_t dx = (int64_t)packet.x - x, dy = (int64_t)packet.y - y;
  return dt >= -16 && dt <= 16 && dx >= -2 && dx <= 2 && dy >= -2 && dy <= 2;
}

static inline int wintab_match_contact(wintab_contact *contact, wintab_packet packet, int first, uint32_t time,
                                       int32_t x, int32_t y) {
  int32_t dt = (int32_t)(packet.time - time);
  if (first) {
    contact->count = 0;
    int64_t dx = (int64_t)packet.x - x, dy = (int64_t)packet.y - y;
    if (dt < -32 || dt > 16 || dx < -8 || dx > 8 || dy < -8 || dy > 8)
      return 0;
  } else if (!contact->count || packet.cursor != contact->packets[0].cursor || dt > 16 ||
             contact->count == sizeof contact->packets / sizeof *contact->packets) {
    contact->count = 0;
    return 0;
  }
  contact->packets[contact->count++] = packet;
  return wintab_matches_mouse(packet, time, x, y);
}

#endif
