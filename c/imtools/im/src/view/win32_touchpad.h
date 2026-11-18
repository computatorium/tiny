#include <hidsdi.h>
#include <stddef.h>

enum {
  PAD_DIGITIZER = 0x0d,
  PAD_USAGE = 0x05,
  PAD_TIP = 0x42,
  PAD_CONTACTS = 0x54,
  PAD_PRESSURE = 0x30,
  PAD_SENSOR = 0x20,
  PAD_FORCE = 0x494
};

static struct {
  HANDLE device, owner;
  PHIDP_PREPARSED_DATA descriptor;
  HIDP_VALUE_CAPS *axes;
  USHORT count;
  RAWINPUT *packet;
  UINT capacity;
  DWORD time, press_time;
  BOOL pressed, drawing, awaiting_click;
  POINT point;
  double pressure;
} pad;

static void pad_forget(void) {
  free(pad.descriptor);
  free(pad.axes);
  pad.descriptor = NULL;
  pad.axes = NULL;
  pad.count = 0;
  pad.device = pad.owner = NULL;
  pad.awaiting_click = pad.drawing = pad.pressed = FALSE;
  pad.pressure = -1;
}

static void pad_device(HANDLE device) {
  pad_forget();
  pad.device = device;
  UINT size = 0;
  HIDP_CAPS caps;
  if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, NULL, &size) != 0 || !size || size > 1024 * 1024 ||
      !(pad.descriptor = malloc(size)) ||
      GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, pad.descriptor, &size) == (UINT)-1 ||
      HidP_GetCaps(pad.descriptor, &caps) != HIDP_STATUS_SUCCESS || caps.UsagePage != PAD_DIGITIZER ||
      caps.Usage != PAD_USAGE || !caps.NumberInputValueCaps)
    return;
  USHORT n = caps.NumberInputValueCaps;
  pad.axes = calloc(n, sizeof *pad.axes);
  if (!pad.axes || HidP_GetValueCaps(HidP_Input, pad.axes, &n, pad.descriptor) != HIDP_STATUS_SUCCESS)
    return;
  for (USHORT i = 0; i < n; i++) {
    HIDP_VALUE_CAPS a = pad.axes[i];
    USAGE usage = a.UsagePage == PAD_SENSOR ? PAD_FORCE : PAD_PRESSURE;
    if ((a.UsagePage == PAD_DIGITIZER || a.UsagePage == PAD_SENSOR) && a.LogicalMin >= 0 &&
        a.LogicalMax > a.LogicalMin &&
        (a.IsRange ? a.Range.UsageMin <= usage && usage <= a.Range.UsageMax : a.NotRange.Usage == usage))
      pad.axes[pad.count++] = a;
  }
}

static int pad_usage(USAGE page, USAGE usage, USHORT link, char *report, ULONG length) {
  USAGE usages[32];
  ULONG count = sizeof usages / sizeof *usages;
  if (HidP_GetUsages(HidP_Input, page, link, usages, &count, pad.descriptor, report, length) != HIDP_STATUS_SUCCESS)
    return 0;
  for (ULONG i = 0; i < count; i++)
    if (usages[i] == usage)
      return 1;
  return 0;
}

static double pad_report(char *report, ULONG length, DWORD time) {
  // A report with multiple contacts cannot identify the finger moving the cursor.
  ULONG fingers;
  if (HidP_GetUsageValue(HidP_Input, PAD_DIGITIZER, 0, PAD_CONTACTS, &fingers, pad.descriptor, report, length) !=
      HIDP_STATUS_SUCCESS)
    return -1;
  BOOL down = pad_usage(9, 1, 0, report, length);
  if (down && !pad.pressed)
    pad.press_time = time;
  pad.pressed = down;
  if (fingers != 1)
    return -1;
  for (USHORT i = 0; i < pad.count; i++) {
    const HIDP_VALUE_CAPS *axis = &pad.axes[i];
    BOOL force = axis->UsagePage == PAD_SENSOR;
    if (!force && !pad_usage(PAD_DIGITIZER, PAD_TIP, axis->LinkCollection, report, length))
      continue;
    ULONG value;
    if (HidP_GetUsageValue(HidP_Input, axis->UsagePage, axis->LinkCollection, force ? PAD_FORCE : PAD_PRESSURE, &value,
                           pad.descriptor, report, length) == HIDP_STATUS_SUCCESS &&
        value >= (ULONG)axis->LogicalMin && value <= (ULONG)axis->LogicalMax)
      return (double)(value - (ULONG)axis->LogicalMin) / (axis->LogicalMax - axis->LogicalMin);
  }
  return -1;
}

static int pad_input(HRAWINPUT input, DWORD time) {
  UINT size = 0;
  if (GetRawInputData(input, RID_INPUT, NULL, &size, sizeof(RAWINPUTHEADER)) != 0 ||
      size < offsetof(RAWINPUT, data.hid.bRawData) || size > 1024 * 1024)
    return 0;
  if (size > pad.capacity) {
    RAWINPUT *packet = realloc(pad.packet, size);
    if (!packet)
      return 0;
    pad.packet = packet;
    pad.capacity = size;
  }
  UINT received = GetRawInputData(input, RID_INPUT, pad.packet, &size, sizeof(RAWINPUTHEADER));
  if (received == (UINT)-1 || received != size || size < offsetof(RAWINPUT, data.hid.bRawData) ||
      pad.packet->header.dwType != RIM_TYPEHID || (pad.owner && pad.owner != pad.packet->header.hDevice))
    return 0;
  if (pad.device != pad.packet->header.hDevice) {
    BOOL drawing = pad.drawing;
    pad_device(pad.packet->header.hDevice);
    pad.drawing = drawing;
  }
  RAWHID *hid = &pad.packet->data.hid;
  if (!pad.count || !hid->dwSizeHid || hid->dwCount > (size - offsetof(RAWINPUT, data.hid.bRawData)) / hid->dwSizeHid)
    return 0;
  pad.pressure = -1;
  for (DWORD i = 0; i < hid->dwCount; i++)
    pad.pressure = pad_report((char *)hid->bRawData + (size_t)i * hid->dwSizeHid, hid->dwSizeHid, time);
  pad.time = time;
  return pad.pressure >= 0;
}
