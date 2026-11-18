#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#ifndef UNICODE
#define UNICODE
#endif
#include "brush_preview.h"
#include "edit.h"
#include "im.h"
#include "menu.h"
#include "paintbar.h"
#include "theme_win32.h"
#include "win32_wintab.h"
#include "../../../desktop/icon_resource.h"
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>
#include "win32_touchpad.h"
enum { WORK_TIMER = 1, WINTAB_TIMER, HINT_TIMER };
#include "win32_paint.h"

static uint32_t *fb;
static size_t cap;
static ViewBacking backing;
static int fullscreen, failed, drawn, dirty = 1;
static POINT pan_point, zoom_point;
static int panning, thumbnail_pan, thumbnail_zoom;
static BOOL(WINAPI *input_source)(INPUT_MESSAGE_SOURCE *);
static UINT32 pen_pointer, pen_in_range;
static int mouse_pressed, mouse_can_adopt;
static POINT mouse_down_point;
static DWORD mouse_down_time;
static wintab_packet ink_down;
static int have_ink_down;
static POINTER_PEN_INFO *pen_history;
static size_t pen_history_cap;
static UINT64 pen_clock;
static double pen_clock_ms, pen_ms_per_tick, pen_end_ms = -1;
static struct {
  HMODULE library;
  HANDLE context;
  UINT(WINAPI *info)(UINT, UINT, void *);
  HANDLE(WINAPI *open)(HWND, wintab_context *, BOOL);
  BOOL(WINAPI *close)(HANDLE);
  BOOL(WINAPI *enable)(HANDLE, BOOL);
  BOOL(WINAPI *overlap)(HANDLE, BOOL);
  int(WINAPI *packets)(HANDLE, int, wintab_packet *);
  wintab_axis axis;
  wintab_packet last_down;
  wintab_contact provisional;
  int have_last_down;
  UINT device, cursor, tip_mask;
  int relative, pending, leaving, tip_down, pressed;
} tablet;
static double zoom_distance;
static wchar_t title[1024];
static WINDOWPLACEMENT placement = {.length = sizeof(WINDOWPLACEMENT)};

static struct {
  HMODULE module;
  HWND window, surface;
  TOOLINFOW tool;
  const char *label;
  wchar_t text[128];
  POINT point;
} hint;

static void win32_hint_open(HWND owner) {
  hint.module = LoadLibraryExW(L"comctl32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!hint.module)
    return;
  BOOL(WINAPI * init)(const INITCOMMONCONTROLSEX *) =
      (BOOL(WINAPI *)(const INITCOMMONCONTROLSEX *))GetProcAddress(hint.module, "InitCommonControlsEx");
  INITCOMMONCONTROLSEX controls = {.dwSize = sizeof controls, .dwICC = ICC_BAR_CLASSES};
  if (!init || !init(&controls))
    return;
  HINSTANCE instance = GetModuleHandleW(NULL);
  hint.window =
      CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                      CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, owner, NULL, instance, NULL);
  if (!hint.window)
    return;
  hint.tool = (TOOLINFOW){.cbSize = TTTOOLINFOW_V2_SIZE,
                          .uFlags = TTF_IDISHWND | TTF_TRACK,
                          .hwnd = owner,
                          .uId = (UINT_PTR)owner,
                          .hinst = instance,
                          .lpszText = hint.text};
  if (!SendMessageW(hint.window, TTM_ADDTOOLW, 0, (LPARAM)&hint.tool)) {
    DestroyWindow(hint.window);
    hint.window = NULL;
  }
}

static void win32_hint_clear(HWND source) {
  if (!hint.surface || (source && hint.surface != source))
    return;
  KillTimer(hint.surface, HINT_TIMER);
  SendMessageW(hint.window, TTM_TRACKACTIVATE, FALSE, (LPARAM)&hint.tool);
  hint.surface = NULL;
  hint.label = NULL;
}

static const char *win32_hint_label(HWND source, POINT point) {
  int floating = source == paint_window.window;
  return view_paint_visible() && floating == view_paint_detached() ? paintbar_hint(point.x, point.y) : NULL;
}

static void win32_hint_update(HWND source, POINT point) {
  if (!hint.window)
    return;
  const char *label = win32_hint_label(source, point);
  if (hint.surface != source || hint.label != label) {
    win32_hint_clear(NULL);
    if (label && SetTimer(source, HINT_TIMER, 550, NULL)) {
      hint.surface = source;
      hint.label = label;
    }
  }
  hint.point = point;
}

static void win32_hint_show(HWND source) {
  KillTimer(source, HINT_TIMER);
  if (hint.surface != source)
    return;
  POINT where = hint.point;
  if (!IsWindowVisible(source) || win32_hint_label(source, where) != hint.label || !ClientToScreen(source, &where) ||
      !MultiByteToWideChar(CP_UTF8, 0, hint.label, -1, hint.text, ARRAYSIZE(hint.text))) {
    win32_hint_clear(source);
    return;
  }
  SendMessageW(hint.window, TTM_UPDATETIPTEXTW, 0, (LPARAM)&hint.tool);
  where.y += MulDiv(18, paint_dpi(source), USER_DEFAULT_SCREEN_DPI);
  SendMessageW(hint.window, TTM_TRACKPOSITION, 0, MAKELPARAM(where.x, where.y));
  SendMessageW(hint.window, TTM_TRACKACTIVATE, TRUE, (LPARAM)&hint.tool);
}

static void win32_hint_close(void) {
  win32_hint_clear(NULL);
  if (hint.window)
    DestroyWindow(hint.window);
  if (hint.module)
    FreeLibrary(hint.module);
  memset(&hint, 0, sizeof hint);
}

static void redraw(HWND h) {
  paint_sync_visibility(h);
  dirty = 1;
  InvalidateRect(h, NULL, FALSE);
  if (paint_window.window)
    InvalidateRect(paint_window.window, NULL, FALSE);
}

static void invalidate_regions(HWND h, const ViewRect *damage, int count) {
  if (count)
    dirty = 1;
  for (int i = 0; i < count; i++) {
    ViewRect r = damage[i];
    RECT bounds = {r.x, r.y, r.x + r.w, r.y + r.h};
    InvalidateRect(h, &bounds, FALSE);
  }
}

static void redraw_hover(HWND h, double x, double y) {
  ViewRect damage[VIEW_DAMAGE_MAX];
  int count = view_hover_damage(x, y, damage);
  invalidate_regions(h, damage, count);
}

static void refresh_window_theme(void *context) {
  dirty = 1;
  win32_theme_refresh((HWND)context);
}

static void update_title(HWND h) {
  wchar_t next[sizeof title / sizeof *title];
  if (MultiByteToWideChar(CP_ACP, 0, view_title(), -1, next, sizeof next / sizeof *next) && wcscmp(title, next)) {
    SetWindowTextW(h, next);
    wcscpy(title, next);
  }
}

static void redraw_changed(HWND h) {
  paint_sync_visibility(h);
  RECT rc;
  if (!GetClientRect(h, &rc) || rc.right <= 0 || rc.bottom <= 0)
    return;
  ViewRect damage[VIEW_DAMAGE_MAX];
  int count = view_current_damage(&backing.rendered, rc.right, rc.bottom, damage);
  invalidate_regions(h, damage, count);
  if (!count)
    update_title(h);
  if (paint_window.window)
    InvalidateRect(paint_window.window, NULL, FALSE);
}

int view_win32_open(void) {
  wchar_t path[32768] = L"";
  OPENFILENAMEW dialog = {.lStructSize = sizeof dialog,
                          .lpstrTitle = L"Open Image",
                          .lpstrFilter = L"All files\0*.*\0",
                          .lpstrFile = path,
                          .nMaxFile = sizeof path / sizeof *path,
                          .Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER};
  if (!GetOpenFileNameW(&dialog)) {
    if (!CommDlgExtendedError())
      return 0;
    MessageBoxW(NULL, L"Could not open the file chooser.", L"Open Image", MB_ICONERROR);
    return 1;
  }
  BOOL lossy = FALSE;
  BOOL *fallback = GetACP() == CP_UTF8 ? NULL : &lossy;
  int count = WideCharToMultiByte(CP_ACP, 0, path, -1, NULL, 0, NULL, fallback);
  char *selected = count > 0 && !lossy ? malloc((size_t)count) : NULL;
  if (!selected || !WideCharToMultiByte(CP_ACP, 0, path, -1, selected, count, NULL, fallback) || lossy) {
    free(selected);
    MessageBoxW(NULL, L"Could not read the selected path.", L"Open Image", MB_ICONERROR);
    return 1;
  }
  int result = view_paths(&selected, 1, 0, 1);
  free(selected);
  if (result)
    MessageBoxW(NULL, L"Could not open the selected image.", L"Open Image", MB_ICONERROR);
  return result;
}

static void export_collision(HWND parent) {
  MessageBoxW(parent, L"A file already exists at that location. Choose a new name or folder for the export.",
              L"Export Image", MB_OK | MB_ICONWARNING);
}

static UINT_PTR CALLBACK export_file_ok(HWND hook, UINT message, WPARAM wp, LPARAM lp) {
  (void)wp;
  if (message != WM_NOTIFY)
    return 0;
  const OFNOTIFYW *notify = (const OFNOTIFYW *)lp;
  if (notify->hdr.code != CDN_FILEOK)
    return 0;
  const wchar_t *path = notify->lpOFN->lpstrFile;
  const wchar_t *ext = wcsrchr(path, L'.');
  HWND dialog = GetParent(hook);
  if (!ext || CompareStringOrdinal(ext + 1, -1, notify->lpOFN->lpstrDefExt, -1, TRUE) != CSTR_EQUAL) {
    wchar_t message[96];
    swprintf(message, sizeof message / sizeof *message, L"Enter a name ending in .%ls.", notify->lpOFN->lpstrDefExt);
    MessageBoxW(dialog, message, L"Export Image", MB_OK | MB_ICONWARNING);
  } else if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
    export_collision(dialog);
  else
    return 0;
  SetWindowLongPtrW(hook, DWLP_MSGRESULT, 1);
  return 1;
}

static void export_image(HWND h) {
  wchar_t path[32768], extension[16], filter[64] = {0};
  swprintf(extension, sizeof extension / sizeof *extension, L"%hs", view_export_extension());
  swprintf(path, sizeof path / sizeof *path, L"edited.%ls", extension);
  int n = swprintf(filter, sizeof filter / sizeof *filter, L"Image (*.%ls)", extension);
  swprintf(filter + n + 1, sizeof filter / sizeof *filter - n - 1, L"*.%ls", extension);
  OPENFILENAMEW ofn = {0};
  ofn.lStructSize = sizeof ofn;
  ofn.hwndOwner = h;
  ofn.lpstrFilter = filter;
  ofn.lpstrFile = path;
  ofn.nMaxFile = sizeof path / sizeof *path;
  ofn.lpstrDefExt = extension;
  ofn.lpstrTitle = L"Export Image — choose a new file";
  ofn.Flags =
      OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | OFN_ENABLEHOOK | OFN_ENABLESIZING | OFN_NOTESTFILECREATE;
  ofn.lpfnHook = export_file_ok;
  while (GetSaveFileNameW(&ofn)) {
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, NULL, 0, NULL, NULL);
    char *utf8 = count > 0 ? malloc((size_t)count) : NULL;
    if (!utf8) {
      MessageBoxW(h, count > 0 ? L"Not enough memory for export path" : L"Invalid export path", L"Export failed",
                  MB_OK | MB_ICONERROR);
      break;
    }
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, utf8, count, NULL, NULL)) {
      MessageBoxW(h, L"Invalid export path", L"Export failed", MB_OK | MB_ICONERROR);
      free(utf8);
      break;
    }
    int result = view_export(utf8), error = errno;
    free(utf8);
    if (!result)
      break;
    if (error == EEXIST) {
      export_collision(h);
      continue;
    }
    MessageBoxA(h, view_status(), "Export failed", MB_OK | MB_ICONERROR);
    break;
  }
}

static HGLOBAL clipboard_png(void) {
  uint8_t *bytes = NULL;
  size_t size = 0;
  if (view_copy_png(&bytes, &size))
    return NULL;
  HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, size);
  void *memory = data ? GlobalLock(data) : NULL;
  if (memory) {
    memcpy(memory, bytes, size);
    GlobalUnlock(data);
  } else if (data) {
    GlobalFree(data);
    data = NULL;
  }
  free(bytes);
  return data;
}

static HGLOBAL clipboard_dib(void) {
  int w, h;
  const uint8_t *rgba = view_image_rgba(&w, &h);
  if (!rgba)
    return NULL;
  uint64_t bytes = (uint64_t)w * h * 4;
  if (!bytes || bytes > UINT32_MAX || bytes > SIZE_MAX - sizeof(BITMAPV5HEADER))
    return NULL;
  HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPV5HEADER) + (size_t)bytes);
  BITMAPV5HEADER *dib = data ? GlobalLock(data) : NULL;
  if (!dib) {
    if (data)
      GlobalFree(data);
    return NULL;
  }
  *dib = (BITMAPV5HEADER){.bV5Size = sizeof *dib,
                          .bV5Width = w,
                          .bV5Height = h,
                          .bV5Planes = 1,
                          .bV5BitCount = 32,
                          .bV5Compression = BI_BITFIELDS,
                          .bV5SizeImage = (DWORD)bytes,
                          .bV5RedMask = 0x00ff0000,
                          .bV5GreenMask = 0x0000ff00,
                          .bV5BlueMask = 0x000000ff,
                          .bV5AlphaMask = 0xff000000,
                          .bV5CSType = LCS_sRGB,
                          .bV5Intent = LCS_GM_IMAGES};
  uint8_t *bgra = (uint8_t *)(dib + 1);
  for (int y = h; y-- > 0;) {
    const uint8_t *p = rgba + (size_t)y * w * 4;
    for (int x = 0; x < w; x++, p += 4, bgra += 4) {
      bgra[0] = p[2];
      bgra[1] = p[1];
      bgra[2] = p[0];
      bgra[3] = p[3];
    }
  }
  GlobalUnlock(data);
  return data;
}

static void copy_image(HWND h) {
  UINT png_format = RegisterClipboardFormatW(L"PNG");
  HGLOBAL png = png_format ? clipboard_png() : NULL, dib = clipboard_dib();
  int copied = 0;
  BOOL open = FALSE;
  for (int i = 0; (png || dib) && i < 5 && !open; i++) {
    open = OpenClipboard(h);
    if (!open && i < 4)
      Sleep(5);
  }
  if (open) {
    if (EmptyClipboard()) {
      if (png && SetClipboardData(png_format, png))
        png = NULL, copied = 1;
      if (dib && SetClipboardData(CF_DIBV5, dib))
        dib = NULL, copied = 1;
    }
    CloseClipboard();
  }
  if (png)
    GlobalFree(png);
  if (dib)
    GlobalFree(dib);
  view_copy_status(copied);
  if (!copied)
    MessageBoxW(h, L"Could not copy image", L"im", MB_OK | MB_ICONERROR);
}

static HMENU tools_menu(enum view_menu_page page);

enum { COLOR_ALPHA = 0x6701 };

static UINT_PTR CALLBACK color_hook(HWND h, UINT message, WPARAM wp, LPARAM lp) {
  if (message == WM_INITDIALOG) {
    CHOOSECOLORW *options = (CHOOSECOLORW *)lp;
    unsigned *alpha = (unsigned *)options->lCustData;
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)alpha);
    RECT frame, client, units = {7, 3, 94, 16};
    if (!GetWindowRect(h, &frame) || !GetClientRect(h, &client) || !MapDialogRect(h, &units))
      return FALSE;
    int extra = units.bottom + 2 * units.top;
    SetWindowPos(h, NULL, 0, 0, frame.right - frame.left, frame.bottom - frame.top + extra,
                 SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
    HWND label = CreateWindowExW(0, L"STATIC", L"&Alpha (0–255)", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, units.left,
                                 client.bottom + units.top, units.right, units.bottom, h, NULL, NULL, NULL);
    HWND field = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", NULL, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
                                 units.right, client.bottom + units.top, 5 * units.left, units.bottom, h,
                                 (HMENU)(INT_PTR)COLOR_ALPHA, NULL, NULL);
    HFONT font = (HFONT)SendDlgItemMessageW(h, IDOK, WM_GETFONT, 0, 0);
    SendMessageW(label, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(field, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(field, EM_SETLIMITTEXT, 3, 0);
    SetDlgItemInt(h, COLOR_ALPHA, *alpha, FALSE);
    SetWindowTextA(h, view_color_title());
  } else if (message == WM_COMMAND && LOWORD(wp) == IDOK && GetDlgItem(h, COLOR_ALPHA)) {
    BOOL valid;
    UINT alpha = GetDlgItemInt(h, COLOR_ALPHA, &valid, FALSE);
    if (!valid || alpha > 255) {
      SetFocus(GetDlgItem(h, COLOR_ALPHA));
      SendDlgItemMessageW(h, COLOR_ALPHA, EM_SETSEL, 0, -1);
      return TRUE;
    }
    unsigned *value = (unsigned *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (value)
      *value = alpha;
  }
  return FALSE;
}

static void choose_brush_color(HWND h) {
  static COLORREF palette[16];
  uint32_t rgba = view_color_initial();
  unsigned alpha = rgba & 255;
  CHOOSECOLORW dialog = {.lStructSize = sizeof dialog,
                         .hwndOwner = h,
                         .rgbResult = RGB(rgba >> 24, rgba >> 16, rgba >> 8),
                         .lpCustColors = palette,
                         .Flags = CC_RGBINIT | CC_FULLOPEN | CC_ENABLEHOOK,
                         .lpfnHook = color_hook,
                         .lCustData = (LPARAM)&alpha};
  if (ChooseColorW(&dialog)) {
    uint32_t r = GetRValue(dialog.rgbResult), g = GetGValue(dialog.rgbResult), b = GetBValue(dialog.rgbResult);
    view_color_accept(r << 24 | g << 16 | b << 8 | alpha);
  } else
    view_color_cancel();
}

static void toggle_fullscreen(HWND h) {
  if (!fullscreen) {
    MONITORINFO mi = {.cbSize = sizeof mi};
    if (!GetWindowPlacement(h, &placement) || !GetMonitorInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi))
      return;
    fullscreen = 1;
    SetWindowLongPtr(h, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
  } else {
    fullscreen = 0;
    SetWindowLongPtr(h, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
    SetWindowPlacement(h, &placement);
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
  }
}

static HBITMAP brush_menu_bitmap(int kind, int width, int height, double scale) {
  BITMAPINFO format = {{sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0, 0, 0, 0}}};
  void *bits = NULL;
  HBITMAP bitmap = CreateDIBSection(NULL, &format, DIB_RGB_COLORS, &bits, NULL, 0);
  if (!bitmap)
    return NULL;
  uint32_t *pixels = bits;
  uint32_t background = view_theme()->canvas;
  for (int i = 0; i < width * height; i++)
    pixels[i] = background;
  view_brush_preview(pixels, width, 0, 0, width, height, kind, view_brush_size(), view_brush_color(), background,
                     scale);
  for (int i = 0; i < width * height; i++)
    pixels[i] |= UINT32_C(0xff000000);
  return bitmap;
}

static int brush_picker(HWND owner, HWND source, POINT point) {
  ViewRect anchor;
  int anchored = view_brush_anchor(source == paint_window.window, point.x, point.y, &anchor);
  if (!anchored && source != paint_window.window && paint_window.window && IsWindowVisible(paint_window.window)) {
    source = paint_window.window;
    point = (POINT){-1, -1};
    anchored = view_brush_anchor(1, point.x, point.y, &anchor);
  }
  UINT dpi = paint_dpi(source);
  if (!anchored)
    anchor = (ViewRect){point.x < 0 ? MulDiv(16, dpi, USER_DEFAULT_SCREEN_DPI) : point.x,
                        point.y < 0 ? MulDiv(20, dpi, USER_DEFAULT_SCREEN_DPI) : point.y, 0, 0};
  POINT top = {anchor.x, anchor.y}, bottom = {anchor.x + anchor.w, anchor.y + anchor.h};
  if (!ClientToScreen(source, &top) || !ClientToScreen(source, &bottom))
    return 0;
  HMENU menu = CreatePopupMenu();
  if (!menu)
    return 0;
  win32_hint_clear(NULL);
  HBITMAP previews[IM_BRUSH_COUNT] = {0};
  int width = MulDiv(76, dpi, USER_DEFAULT_SCREEN_DPI), height = MulDiv(23, dpi, USER_DEFAULT_SCREEN_DPI);
  for (int kind = 0; kind < IM_BRUSH_COUNT; kind++) {
    wchar_t name[64];
    if (!MultiByteToWideChar(CP_UTF8, 0, im_brush_name(kind), -1, name, ARRAYSIZE(name)))
      continue;
    previews[kind] = brush_menu_bitmap(kind, width, height, (double)dpi / USER_DEFAULT_SCREEN_DPI);
    MENUITEMINFOW item = {.cbSize = sizeof item,
                          .fMask = MIIM_ID | MIIM_STRING | (previews[kind] ? MIIM_BITMAP : 0),
                          .wID = (UINT)(1 + kind),
                          .dwTypeData = name,
                          .hbmpItem = previews[kind]};
    InsertMenuItemW(menu, (UINT)GetMenuItemCount(menu), TRUE, &item);
  }
  CheckMenuRadioItem(menu, 1, IM_BRUSH_COUNT, (UINT)(1 + view_brush_type()), MF_BYCOMMAND);
  TPMPARAMS params = {.cbSize = sizeof params, .rcExclude = {top.x, top.y, bottom.x, bottom.y}};
  HWND foreground = GetForegroundWindow();
  HWND host = foreground && foreground == paint_window.window ? foreground : owner;
  UINT choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, top.x, bottom.y, host,
                                 anchored ? &params : NULL);
  DestroyMenu(menu);
  for (int i = 0; i < IM_BRUSH_COUNT; i++)
    if (previews[i])
      DeleteObject(previews[i]);
  return choice >= 1 && choice <= IM_BRUSH_COUNT ? K_BRUSH_TYPE_BASE + (int)choice - 1 : 0;
}

static void key_from(HWND h, HWND source, int k, POINT point) {
  int r = view_key(k);
  if (r)
    win32_hint_clear(NULL);
  if (r < 0)
    DestroyWindow(h);
  else {
    if (r == VIEW_EXPORT)
      export_image(h);
    else if (r == VIEW_COPY)
      copy_image(h);
    else if (r == VIEW_BRUSH_COLOR)
      choose_brush_color(source);
    else if (r == VIEW_ADD_MENU) {
      HMENU menu = tools_menu(VIEW_MENU_ADD_SWATCH);
      if (menu) {
        ViewRect a;
        POINT anchor = point;
        if (view_add_anchor(source == paint_window.window, &a))
          anchor = (POINT){a.x, a.y + a.h};
        ClientToScreen(source, &anchor);
        int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, anchor.x, anchor.y, 0, source, NULL);
        DestroyMenu(menu);
        if (command)
          key_from(h, source, command, point);
      }
    } else if (r == VIEW_HELP)
      MessageBoxA(h, view_help(), "im Help", MB_OK);
    else if (r == VIEW_FULLSCREEN)
      toggle_fullscreen(h);
    else if (r == VIEW_BRUSH_PICKER) {
      paint_sync_visibility(h);
      int command = brush_picker(h, source, point);
      if (command)
        view_key(command);
    } else if (r == VIEW_PAINT_DOCK) {
      if (paint_window.window)
        paint_close(h);
      else
        paint_open(h);
    }
    if (r == 1 && view_restore_key(k))
      redraw_changed(h);
    else if (r)
      redraw(h);
  }
}

static void key(HWND h, int k) { key_from(h, h, k, (POINT){-1, -1}); }

static void win32_char(HWND owner, HWND source, WPARAM wp) {
  int command = (int)wp;
  if (wp == 3)
    command = K_COPY;
  else if (wp == 19)
    command = 's';
  else if (wp == 25)
    command = K_REDO;
  else if (wp == 26)
    command = GetKeyState(VK_SHIFT) < 0 ? K_REDO : K_UNDO;
  key_from(owner, source, command, (POINT){-1, -1});
}

static HMENU tools_menu(enum view_menu_page page) {
  HMENU menu = CreatePopupMenu();
  if (!menu)
    return NULL;
  const struct view_menu_group *group = view_menu_group(page);
  for (size_t i = 0; i < group->count; i++) {
    const struct view_menu_item *item = &group->items[i];
    wchar_t label[96];
    if (item->submenu) {
      HMENU child = tools_menu(item->submenu);
      swprintf(label, sizeof label / sizeof *label, L"%hs", item->label);
      if (child && !AppendMenuW(menu, MF_POPUP, (UINT_PTR)child, label))
        DestroyMenu(child);
      continue;
    }
    swprintf(label, sizeof label / sizeof *label, L"%hs%hs%hs", item->label, *item->shortcut ? "\t" : "",
             item->shortcut);
    UINT flags = MF_STRING;
    if (!view_menu_enabled(item->key))
      flags |= MF_GRAYED;
    if (view_menu_checked(item))
      flags |= MF_CHECKED;
    AppendMenuW(menu, flags, (UINT_PTR)item->key, label);
  }
  return menu;
}

static double input_time(DWORD timestamp) {
  ULONGLONG now = GetTickCount64();
  // Message timestamps contain only the low 32 bits of uptime.
  return (double)now + (LONG)(timestamp - (DWORD)now);
}

static double message_time(void) { return input_time((DWORD)GetMessageTime()); }

static int duplicate_pen_mouse(void) {
  return ((ULONG_PTR)GetMessageExtraInfo() & 0xffffff80u) == 0xff515700u &&
         (pen_pointer || paint_window.pen_pointer || message_time() == pen_end_ms ||
          (DWORD)GetMessageTime() == paint_window.pen_end_time);
}

static int main_pointer_sample(HWND h, int phase, POINT point, double time, double pressure) {
  int grip = paint_grip(h, phase == VIEW_POINTER_PRESSURE_DOWN ? VIEW_POINTER_DOWN : phase, point);
  if (grip == PAINT_GRIP_TOGGLE)
    return K_PAINT_DOCK;
  return grip == PAINT_GRIP_NONE ? view_pointer_sample(phase, point.x, point.y, time, pressure) : 0;
}

static void cancel_pointer(HWND h) {
  pad.drawing = pad.awaiting_click = FALSE;
  pad.owner = NULL;
  mouse_pressed = 0;
  tablet.pressed = 0;
  tablet.provisional.count = 0;
  if (pen_pointer)
    pen_end_ms = message_time();
  pen_pointer = 0;
  main_pointer_sample(h, VIEW_POINTER_CANCEL, (POINT){0, 0}, message_time(), -1);
  if (GetCapture() == h)
    ReleaseCapture();
  redraw_changed(h);
}

static void win32_context(HWND owner, HWND source, LPARAM position) {
  win32_hint_clear(NULL);
  if (source == owner)
    cancel_pointer(owner);
  else
    SendMessageW(source, WM_CANCELMODE, 0, 0);

  POINT screen = {GET_X_LPARAM(position), GET_Y_LPARAM(position)}, point = screen;
  int swatch = 0;
  if (position == (LPARAM)-1) {
    screen = (POINT){20, 20};
    ClientToScreen(source, &screen);
  } else if (ScreenToClient(source, &point)) {
    swatch = view_paint_context(source == paint_window.window, point.x, point.y);
  }
  HMENU menu = tools_menu(swatch ? VIEW_MENU_SWATCH : VIEW_MENU_TOOLS);
  if (!menu)
    return;
  int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, source, NULL);
  DestroyMenu(menu);
  if (chosen)
    key_from(owner, source, chosen, point);
}

static void wintab_close(HWND h) {
  if (tablet.pressed)
    cancel_pointer(h);
  KillTimer(h, WINTAB_TIMER);
  HANDLE context = tablet.context;
  tablet.context = NULL;
  tablet.pending = tablet.leaving = tablet.tip_down = 0;
  tablet.have_last_down = 0;
  tablet.provisional.count = 0;
  if (context)
    tablet.close(context);
}

static void wintab_open(HWND h) {
  wintab_context context;
  if (!tablet.info || tablet.context || tablet.info(WT_SYSTEM_CONTEXT, 0, &context) != sizeof context)
    return;
  context.options |= WT_MESSAGES;
  context.message_base = WT_PACKET;
  context.packet_data = context.move_mask = WT_PACKET_FIELDS;
  context.packet_mode = 0;
  context.button_down_mask = context.button_up_mask = UINT32_MAX;
  if (context.system_width > 0 && context.system_height > 0) {
    context.output_origin[0] = context.system_x;
    context.output_origin[1] = context.system_y;
    context.output_extent[0] = context.system_width;
    context.output_extent[1] = -context.system_height;
  } else if (context.system_mode) {
    context.output_origin[0] = GetSystemMetrics(SM_XVIRTUALSCREEN);
    context.output_origin[1] = GetSystemMetrics(SM_YVIRTUALSCREEN);
    context.output_extent[0] = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    context.output_extent[1] = -GetSystemMetrics(SM_CYVIRTUALSCREEN);
  }
  tablet.device = context.device;
  tablet.cursor = UINT32_MAX;
  tablet.relative = context.system_mode != 0;
  tablet.context = tablet.open(h, &context, GetForegroundWindow() == h);
}

static void wintab_init(HWND h) {
  tablet.library = LoadLibraryExW(L"wintab32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!tablet.library)
    return;
  tablet.info = (UINT(WINAPI *)(UINT, UINT, void *))GetProcAddress(tablet.library, "WTInfoA");
  tablet.open = (HANDLE(WINAPI *)(HWND, wintab_context *, BOOL))GetProcAddress(tablet.library, "WTOpenA");
  tablet.close = (BOOL(WINAPI *)(HANDLE))GetProcAddress(tablet.library, "WTClose");
  tablet.enable = (BOOL(WINAPI *)(HANDLE, BOOL))GetProcAddress(tablet.library, "WTEnable");
  tablet.overlap = (BOOL(WINAPI *)(HANDLE, BOOL))GetProcAddress(tablet.library, "WTOverlap");
  tablet.packets = (int(WINAPI *)(HANDLE, int, wintab_packet *))GetProcAddress(tablet.library, "WTPacketsGet");
  if (!tablet.info || !tablet.open || !tablet.close || !tablet.enable || !tablet.overlap || !tablet.packets) {
    FreeLibrary(tablet.library);
    memset(&tablet, 0, sizeof tablet);
    return;
  }
  wintab_open(h);
}

static void wintab_cursor(UINT cursor) {
  tablet.cursor = cursor;
  tablet.tip_mask = 1;
  UINT category = WT_CURSORS + cursor;
  BYTE physical, logical[32];
  if (tablet.info(category, WT_CURSOR_PRESSURE_BUTTON, &physical) == sizeof physical && physical < sizeof logical &&
      tablet.info(category, WT_CURSOR_BUTTON_MAP, logical) == sizeof logical && logical[physical] < 32)
    tablet.tip_mask = UINT32_C(1) << logical[physical];
  UINT device = tablet.device;
  if (device == UINT32_MAX) {
    UINT count = 0;
    tablet.info(1, 4, &count);
    for (device = 0; device < count; device++) {
      UINT first, cursors;
      if (tablet.info(WT_DEVICES + device, 4, &first) == sizeof first && cursor >= first &&
          tablet.info(WT_DEVICES + device, 3, &cursors) == sizeof cursors && cursor - first < cursors)
        break;
    }
    if (device == count)
      device = 0;
  }
  tablet.axis = (wintab_axis){0};
  tablet.info(WT_DEVICES + device, WT_NORMAL_PRESSURE, &tablet.axis);
}

static void wintab_draw(HWND h, const wintab_packet *packet, int phase, POINT point) {
  if (phase == VIEW_POINTER_DOWN || phase == VIEW_POINTER_PAN_DOWN)
    win32_hint_clear(h);
  int command =
      main_pointer_sample(h, phase, point, input_time(packet->time), wintab_pressure(tablet.axis, packet->pressure));
  if (command)
    key_from(h, h, command, point);
  redraw_changed(h);
}

static void wintab_flush(HWND h) {
  KillTimer(h, WINTAB_TIMER);
  tablet.pending = 0;
  if (!tablet.context)
    return;
  enum { BATCH = 64 };
  wintab_packet packets[BATCH];
  int count;
  while ((count = tablet.packets(tablet.context, BATCH, packets)) > 0) {
    wintab_packet *samples = packets;
    size_t total = count, capacity = BATCH;
    POINT cursor;
    int have_cursor = 1;
    if (tablet.relative) {
      // Anchor the latest relative packet at the system cursor and preserve the earlier deltas.
      while (count == BATCH && capacity <= SIZE_MAX / 2 / sizeof *samples) {
        if (capacity - total < BATCH) {
          wintab_packet *grown = realloc(samples == packets ? NULL : samples, capacity * 2 * sizeof *samples);
          if (!grown)
            break;
          if (samples == packets)
            memcpy(grown, packets, total * sizeof *samples);
          samples = grown;
          capacity *= 2;
        }
        count = tablet.packets(tablet.context, BATCH, samples + total);
        if (count > 0)
          total += count;
      }
      have_cursor = GetCursorPos(&cursor);
    }
    for (size_t i = 0; i < total; i++) {
      const wintab_packet *p = &samples[i];
      if (p->cursor != tablet.cursor)
        wintab_cursor(p->cursor);
      int was_down = tablet.tip_down;
      int down = tablet.tip_down = wintab_tip_down(*p, tablet.tip_mask);
      if (!down)
        tablet.provisional.count = 0;
      if (!have_cursor || pen_pointer || paint_window.pen_pointer || GetForegroundWindow() != h)
        continue;
      POINT point = {p->x, p->y};
      if (tablet.relative) {
        const wintab_packet *latest = &samples[total - 1];
        int64_t x = (int64_t)cursor.x + p->x - latest->x;
        int64_t y = (int64_t)cursor.y + p->y - latest->y;
        if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX)
          continue;
        point = (POINT){x, y};
      }
      wintab_packet mapped = *p;
      mapped.x = point.x;
      mapped.y = point.y;
      if (!tablet.pressed && paint_window.window && WindowFromPoint(point) == paint_window.window)
        continue;
      if (down && !was_down && have_ink_down && wintab_matches_mouse(mapped, ink_down.time, ink_down.x, ink_down.y))
        continue;
      if (mouse_pressed) {
        if (!down || !mouse_can_adopt ||
            !wintab_match_contact(&tablet.provisional, mapped, !was_down, mouse_down_time, mouse_down_point.x,
                                  mouse_down_point.y))
          continue;
        const wintab_packet *first = &tablet.provisional.packets[0];
        POINT start = {first->x, first->y};
        RECT client;
        if (!ScreenToClient(h, &start) || !GetClientRect(h, &client) || !PtInRect(&client, start) ||
            view_controls_over(start.x, start.y))
          continue;
        unsigned count = tablet.provisional.count;
        // Roll back the emulated mouse press and replay the native contact.
        cancel_pointer(h);
        tablet.pressed = 1;
        tablet.last_down = mapped;
        tablet.have_last_down = 1;
        wintab_draw(h, first, VIEW_POINTER_DOWN, start);
        for (unsigned j = 1; j < count; j++) {
          const wintab_packet *sample = &tablet.provisional.packets[j];
          POINT client_point = {sample->x, sample->y};
          if (ScreenToClient(h, &client_point))
            wintab_draw(h, sample, VIEW_POINTER_MOVE, client_point);
        }
        continue;
      }
      ScreenToClient(h, &point);
      if (tablet.pressed || (down && !was_down)) {
        if (!tablet.pressed) {
          RECT client;
          if (!GetClientRect(h, &client) || !PtInRect(&client, point))
            continue;
          tablet.last_down = mapped;
          tablet.have_last_down = 1;
        }
        int phase = tablet.pressed ? (down ? VIEW_POINTER_MOVE : VIEW_POINTER_UP)
                                   : (GetKeyState(VK_MENU) < 0 ? VIEW_POINTER_PAN_DOWN : VIEW_POINTER_DOWN);
        tablet.pressed = down;
        wintab_draw(h, p, phase, point);
      } else if (!down && !pen_in_range)
        redraw_hover(h, point.x, point.y);
    }
    if (samples != packets)
      free(samples);
    if (count < BATCH || !tablet.context)
      break;
  }
  if (tablet.leaving) {
    tablet.leaving = tablet.tip_down = 0;
    if (tablet.pressed)
      cancel_pointer(h);
    else if (!pen_in_range && !mouse_pressed)
      redraw_hover(h, -1, -1);
  }
}

static int pen_sample(HWND h, int phase, const POINTER_PEN_INFO *pen) {
  POINT p = pen->pointerInfo.ptPixelLocation;
  ScreenToClient(h, &p);
  double pressure = pen->penMask & PEN_MASK_PRESSURE ? fmin(pen->pressure / 1024.0, 1) : -1;
  double time = input_time(pen->pointerInfo.dwTime);
  if (pen_clock && pen->pointerInfo.PerformanceCount >= pen_clock)
    time = pen_clock_ms + (pen->pointerInfo.PerformanceCount - pen_clock) * pen_ms_per_tick;
  return main_pointer_sample(h, phase, p, time, pressure);
}

static void pen_move(HWND h, UINT32 id, const POINTER_PEN_INFO *pen) {
  size_t count = pen->pointerInfo.historyCount;
  if (count > 1 && count <= SIZE_MAX / sizeof *pen_history) {
    if (count > pen_history_cap) {
      POINTER_PEN_INFO *history = realloc(pen_history, count * sizeof *history);
      if (history) {
        pen_history = history;
        pen_history_cap = count;
      }
    }
    UINT32 available = count;
    if (pen_history_cap >= count && GetPointerPenInfoHistory(id, &available, pen_history) && available) {
      if (available > count)
        available = count;
      while (available--)
        if ((pen_history[available].pointerInfo.pointerFlags & (POINTER_FLAG_INCONTACT | POINTER_FLAG_CANCELED)) ==
            POINTER_FLAG_INCONTACT)
          pen_sample(h, VIEW_POINTER_MOVE, &pen_history[available]);
      return;
    }
  }
  pen_sample(h, VIEW_POINTER_MOVE, pen);
}

static int pen_message(HWND h, UINT message, WPARAM wp, LPARAM lp) {
  UINT32 id = GET_POINTERID_WPARAM(wp);
  POINTER_PEN_INFO pen = {0};
  if (!GetPointerPenInfo(id, &pen)) {
    POINTER_INPUT_TYPE type;
    if (pen_pointer != id && pen_in_range != id && (!GetPointerType(id, &type) || type != PT_PEN))
      return 0;
    pen = (POINTER_PEN_INFO){
        .pointerInfo = {.ptPixelLocation = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, .dwTime = (DWORD)GetMessageTime()}};
    if (IS_POINTER_INCONTACT_WPARAM(wp))
      pen.pointerInfo.pointerFlags |= POINTER_FLAG_INCONTACT;
    if (IS_POINTER_CANCELED_WPARAM(wp))
      pen.pointerInfo.pointerFlags |= POINTER_FLAG_CANCELED;
  }
  if (message == WM_POINTERLEAVE) {
    if (pen_in_range == id)
      pen_in_range = 0;
  } else
    pen_in_range = id;
  if (mouse_pressed || (pen_pointer && pen_pointer != id))
    return 1;
  if (tablet.pressed) {
    if (message != WM_POINTERDOWN)
      return 1;
    cancel_pointer(h);
  }
  if (pen.pointerInfo.pointerFlags & POINTER_FLAG_CANCELED) {
    if (pen_pointer == id)
      cancel_pointer(h);
  } else if (message == WM_POINTERDOWN) {
    win32_hint_clear(h);
    pen_pointer = id;
    ink_down = (wintab_packet){
        .time = pen.pointerInfo.dwTime, .x = pen.pointerInfo.ptPixelLocation.x, .y = pen.pointerInfo.ptPixelLocation.y};
    have_ink_down = 1;
    pen_clock = pen_ms_per_tick > 0 ? pen.pointerInfo.PerformanceCount : 0;
    pen_clock_ms = input_time(pen.pointerInfo.dwTime);
    SetFocus(h);
    pen_sample(h, GetKeyState(VK_MENU) < 0 ? VIEW_POINTER_PAN_DOWN : VIEW_POINTER_DOWN, &pen);
    redraw_changed(h);
  } else if (message == WM_POINTERUP) {
    if (pen_pointer == id) {
      if (tablet.context)
        wintab_flush(h);
      pen_pointer = 0;
      pen_end_ms = message_time();
      int command = pen_sample(h, VIEW_POINTER_UP, &pen);
      if (command) {
        POINT p = pen.pointerInfo.ptPixelLocation;
        ScreenToClient(h, &p);
        key_from(h, h, command, p);
      }
      redraw_changed(h);
    }
  } else if (pen_pointer == id && message == WM_POINTERUPDATE) {
    if (!(pen.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT))
      cancel_pointer(h);
    else {
      pen_move(h, id, &pen);
      redraw_changed(h);
    }
  } else if (message == WM_POINTERLEAVE) {
    win32_hint_clear(h);
    redraw_hover(h, -1, -1);
  } else if (!(pen.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT)) {
    POINT p = pen.pointerInfo.ptPixelLocation;
    ScreenToClient(h, &p);
    win32_hint_update(h, p);
    redraw_hover(h, p.x, p.y);
  }
  return 1;
}

static void win32_wheel(HWND source, HWND owner, UINT message, WPARAM wp, POINT p) {
  int delta = GET_WHEEL_DELTA_WPARAM(wp);
  if (!owner || !delta)
    return;
  double steps = (double)delta / WHEEL_DELTA;
  int horizontal = message == WM_MOUSEHWHEEL;
  HWND target = paint_window.window ? WindowFromPoint(p) : NULL;
  if (target && target == paint_window.window) {
    if (ScreenToClient(target, &p) && view_paint_scroll(p.x, p.y, horizontal ? steps : -steps))
      redraw(owner);
    return;
  }
  if ((source != owner && target != owner) || !ScreenToClient(owner, &p))
    return;
  if (source != owner) {
    RECT client;
    if (!GetClientRect(owner, &client) || !PtInRect(&client, p))
      return;
  }
  if (view_controls_scroll(p.x, p.y, horizontal ? steps : -steps)) {
    redraw(owner);
    return;
  }
  unsigned keys = GET_KEYSTATE_WPARAM(wp);
  INPUT_MESSAGE_SOURCE device;
  if (horizontal || ((keys & MK_SHIFT) && !(keys & MK_CONTROL))) {
    view_drag((horizontal ? -48 : 48) * steps, 0);
  } else if (!(keys & MK_CONTROL) && input_source && input_source(&device) && device.deviceType == IMDT_TOUCHPAD) {
    view_drag(0, 48 * steps);
  } else {
    view_zoom(pow(1.25, steps), p.x, p.y);
  }
  redraw(owner);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
  switch (m) {
  case WM_PAINT: {
    PAINTSTRUCT ps;
    RECT rc;
    HDC dc = BeginPaint(h, &ps);
    if (IsRectEmpty(&ps.rcPaint)) {
      EndPaint(h, &ps);
      return 0;
    }
    GetClientRect(h, &rc);
    int w = rc.right > 0 ? rc.right : 1, ht = rc.bottom > 0 ? rc.bottom : 1;
    if (view_framebuffer(&fb, &cap, w, ht)) {
      EndPaint(h, &ps);
      failed = 1;
      DestroyWindow(h);
      return 0;
    }
    int updated = dirty;
    if (updated) {
      view_render_backing(&backing, fb, w, ht);
      if (view_work_pending())
        SetTimer(h, WORK_TIMER, VIEW_WORK_TICK_MS, NULL);
      else
        KillTimer(h, WORK_TIMER);
      dirty = 0;
    }
    const RECT area = ps.rcPaint;
    int width = area.right - area.left, height = area.bottom - area.top;
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0, 0, 0, 0}}};
    int copied = StretchDIBits(dc, area.left, area.top, width, height, area.left, 0, width, height,
                               fb + (size_t)area.top * w, &bi, DIB_RGB_COLORS, SRCCOPY);
    EndPaint(h, &ps);
    if (copied <= 0) {
      failed = 1;
      DestroyWindow(h);
      return 0;
    }
    drawn = 1;
    view_ready();
    if (updated)
      update_title(h);
    return 0;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_TIMER:
    if (wp == WORK_TIMER) {
      int changed = view_work_changed();
      if (changed == VIEW_WORK_NOTICE) {
        ViewRect damage[VIEW_DAMAGE_MAX];
        int count = view_notice_damage(&backing.rendered, damage);
        if (count < 0)
          redraw(h);
        else
          invalidate_regions(h, damage, count);
      } else if (changed)
        redraw(h);
      if (!view_work_pending())
        KillTimer(h, WORK_TIMER);
    } else if (wp == WINTAB_TIMER)
      wintab_flush(h);
    else if (wp == HINT_TIMER)
      win32_hint_show(h);
    return 0;
  case WM_SIZE: {
    win32_hint_clear(h);
    RECT rc;
    GetClientRect(h, &rc);
    view_resize(rc.right, rc.bottom);
    redraw(h);
    return 0;
  }
  case WM_DPICHANGED: {
    win32_hint_clear(NULL);
    view_ui_scale((double)LOWORD(wp) / USER_DEFAULT_SCREEN_DPI);
    RECT r = *(const RECT *)lp;
    MONITORINFO mi = {.cbSize = sizeof mi};
    if (fullscreen && GetMonitorInfo(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi))
      r = mi.rcMonitor;
    SetWindowPos(h, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    return 0;
  }
  case WM_CONTEXTMENU:
    win32_context(h, h, lp);
    return 0;
  case WM_KEYDOWN: {
    if (wp == VK_APPS || (wp == VK_F10 && GetKeyState(VK_SHIFT) < 0)) {
      SendMessageW(h, WM_CONTEXTMENU, (WPARAM)h, (LPARAM)-1);
      return 0;
    }
    static const struct {
      WPARAM vk;
      int k;
    } map[] = {{VK_LEFT, K_LEFT}, {VK_RIGHT, K_RIGHT}, {VK_UP, K_UP},
               {VK_DOWN, K_DOWN}, {VK_HOME, K_HOME},   {VK_END, K_END}};
    for (size_t i = 0; i < sizeof map / sizeof *map; i++)
      if (map[i].vk == wp)
        key(h, map[i].k);
    return 0;
  }
  case WM_CHAR:
    win32_char(h, h, wp);
    return 0;
  case WM_GESTURENOTIFY: {
    GESTURECONFIG gestures[] = {
        {GID_ZOOM, GC_ZOOM, 0},
        {GID_PAN, GC_PAN | GC_PAN_WITH_INERTIA,
         GC_PAN_WITH_GUTTER | GC_PAN_WITH_SINGLE_FINGER_HORIZONTALLY | GC_PAN_WITH_SINGLE_FINGER_VERTICALLY},
    };
    SetGestureConfig(h, 0, sizeof gestures / sizeof *gestures, gestures, sizeof *gestures);
    break;
  }
  case WM_GESTURE: {
    HGESTUREINFO handle = (HGESTUREINFO)lp;
    GESTUREINFO gesture = {.cbSize = sizeof gesture};
    if (!GetGestureInfo(handle, &gesture))
      break;
    POINT p = {gesture.ptsLocation.x, gesture.ptsLocation.y};
    ScreenToClient(h, &p);
    if (gesture.dwID == GID_PAN) {
      if (gesture.dwFlags & GF_BEGIN)
        thumbnail_pan = view_controls_over(p.x, p.y);
      if (!(gesture.dwFlags & GF_BEGIN) && panning) {
        if (thumbnail_pan)
          view_controls_scroll(pan_point.x, pan_point.y, (pan_point.x - p.x) / 28.0);
        else
          view_drag(p.x - pan_point.x, p.y - pan_point.y);
        redraw(h);
      }
      pan_point = p;
      panning = !(gesture.dwFlags & GF_END);
    } else if (gesture.dwID == GID_ZOOM) {
      if (gesture.dwFlags & GF_BEGIN)
        thumbnail_zoom = view_controls_over(p.x, p.y);
      double distance = (DWORD)gesture.ullArguments;
      if (!(gesture.dwFlags & GF_BEGIN) && !thumbnail_zoom && zoom_distance > 0 && distance > 0) {
        view_zoom(distance / zoom_distance, zoom_point.x, zoom_point.y);
        view_drag(p.x - zoom_point.x, p.y - zoom_point.y);
        redraw(h);
      }
      zoom_point = p;
      zoom_distance = gesture.dwFlags & GF_END ? 0 : distance;
    } else {
      if (gesture.dwID == GID_BEGIN || gesture.dwID == GID_END) {
        panning = 0;
        zoom_distance = 0;
      }
      break;
    }
    CloseGestureInfoHandle(handle);
    return 0;
  }
  case WM_MOUSEWHEEL:
  case WM_MOUSEHWHEEL:
    win32_hint_clear(NULL);
    win32_wheel(h, h, m, wp, (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
    return 0;
  case WM_POINTERDOWN:
  case WM_POINTERUP:
  case WM_POINTERUPDATE:
  case WM_POINTERENTER:
  case WM_POINTERLEAVE:
    if (pen_message(h, m, wp, lp))
      return 0;
    break;
  case WM_POINTERCAPTURECHANGED: {
    UINT32 id = GET_POINTERID_WPARAM(wp);
    if (pen_pointer == id) {
      if (pen_in_range == id)
        pen_in_range = 0;
      cancel_pointer(h);
      return 0;
    }
    POINTER_INPUT_TYPE type;
    if (GetPointerType(id, &type) && type == PT_PEN)
      return 0;
    break;
  }
  case WM_INPUT: {
    DWORD time = (DWORD)GetMessageTime();
    if (GET_RAWINPUT_CODE_WPARAM(wp) == RIM_INPUT && view_tool() == VIEW_TOOL_BRUSH && pad_input((HRAWINPUT)lp, time) &&
        mouse_pressed &&
        (pad.drawing ||
         (pad.awaiting_click && pad.pressed && time - mouse_down_time <= 16 && pad.press_time == time))) {
      pad.drawing = TRUE;
      pad.owner = pad.device;
      main_pointer_sample(h, VIEW_POINTER_MOVE, pad.point, input_time(time), pad.pressure);
      redraw_changed(h);
    }
    break;
  }
  case WM_INPUT_DEVICE_CHANGE:
    if (wp == GIDC_REMOVAL && (HANDLE)lp == pad.device)
      pad_forget();
    break;
  case WM_LBUTTONDOWN: {
    POINT client = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, point = client;
    DWORD time = (DWORD)GetMessageTime();
    ClientToScreen(h, &point);
    if (tablet.context)
      wintab_flush(h);
    if (pen_pointer || tablet.pressed || duplicate_pen_mouse() ||
        (tablet.have_last_down && wintab_matches_mouse(tablet.last_down, time, point.x, point.y)))
      return 0;
    win32_hint_clear(h);
    mouse_down_time = time;
    mouse_down_point = point;
    tablet.provisional.count = 0;
    int phase = GetKeyState(VK_MENU) < 0 ? VIEW_POINTER_PAN_DOWN : VIEW_POINTER_DOWN;
    mouse_can_adopt =
        phase == VIEW_POINTER_DOWN && view_tool() == VIEW_TOOL_BRUSH && !view_controls_over(client.x, client.y);
    mouse_pressed = 1;
    SetCapture(h);
    INPUT_MESSAGE_SOURCE source;
    BOOL reported_pad = input_source && input_source(&source) && source.deviceType == IMDT_TOUCHPAD;
    // Older drivers promote the pad click to a mouse message at the time of the HID button edge.
    BOOL pad_click = pad.pressed && time - pad.press_time <= 16 && time - pad.time <= 16;
    pad.drawing = mouse_can_adopt && (reported_pad || pad_click);
    pad.awaiting_click = mouse_can_adopt && !pad.drawing && pad.count && pad.pressure >= 0 && time - pad.time <= 16;
    pad.owner = (pad.drawing || pad.awaiting_click) && time - pad.time <= 16 ? pad.device : NULL;
    pad.point = client;
    main_pointer_sample(h, pad.drawing || pad.awaiting_click ? VIEW_POINTER_PRESSURE_DOWN : phase, client,
                        input_time(time), pad.drawing && pad.owner ? pad.pressure : -1);
    redraw_changed(h);
    return 0;
  }
  case WM_LBUTTONUP: {
    double time = message_time();
    if (tablet.context)
      wintab_flush(h);
    if (!mouse_pressed || duplicate_pen_mouse())
      return 0;
    mouse_pressed = 0;
    pad.owner = NULL;
    pad.drawing = pad.awaiting_click = FALSE;
    POINT point = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    int command = main_pointer_sample(h, VIEW_POINTER_UP, point, time, -1);
    if (GetCapture() == h)
      ReleaseCapture();
    if (command)
      key_from(h, h, command, point);
    redraw_changed(h);
    return 0;
  }
  case WM_KILLFOCUS:
    win32_hint_clear(h);
    panning = 0;
    zoom_distance = 0;
    pen_in_range = 0;
    cancel_pointer(h);
    return 0;
  case WM_CANCELMODE:
    win32_hint_clear(h);
    cancel_pointer(h);
    break;
  case WM_CAPTURECHANGED:
    if (mouse_pressed)
      cancel_pointer(h);
    return 0;
  case WM_MOUSELEAVE:
    win32_hint_clear(h);
    if (!pen_pointer && !tablet.pressed)
      redraw_hover(h, -1, -1);
    return 0;
  case WM_MOUSEMOVE: {
    if (pen_pointer || tablet.pressed || duplicate_pen_mouse())
      return 0;
    TRACKMOUSEEVENT tracking = {sizeof tracking, TME_LEAVE, h, 0};
    TrackMouseEvent(&tracking);
    POINT point = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (mouse_pressed && (wp & MK_LBUTTON)) {
      pad.point = point;
      main_pointer_sample(h, VIEW_POINTER_MOVE, point, message_time(), -1);
      redraw_changed(h);
    } else {
      win32_hint_update(h, point);
      redraw_hover(h, point.x, point.y);
    }
    return 0;
  }
  case WT_PACKET:
  case WT_PROXIMITY:
    if (tablet.context &&
        ((m == WT_PACKET && (HANDLE)lp == tablet.context) || (m == WT_PROXIMITY && (HANDLE)wp == tablet.context))) {
      if (m == WT_PROXIMITY)
        tablet.leaving = !LOWORD(lp);
      // Defer WinTab processing so Windows Ink can claim the contact first.
      if (tablet.pressed ||
          (!tablet.pending && !(tablet.pending = SetTimer(h, WINTAB_TIMER, USER_TIMER_MINIMUM, NULL) != 0)))
        wintab_flush(h);
    }
    return 0;
  case WT_CTXOVERLAP:
    if ((HANDLE)wp == tablet.context && tablet.pressed && (lp & 3))
      cancel_pointer(h);
    return 0;
  case WT_CTXCLOSE:
    if ((HANDLE)wp == tablet.context && tablet.context) {
      tablet.context = NULL;
      wintab_close(h);
    }
    return 0;
  case WT_INFOCHANGE:
  case WM_DISPLAYCHANGE:
    wintab_close(h);
    wintab_open(h);
    break;
  case WM_SETTINGCHANGE:
  case WM_FONTCHANGE: {
    unsigned revision = view_theme_revision();
    refresh_window_theme(h);
    if (view_theme_revision() == revision)
      paintbar_close();
    return 0;
  }
  case WM_SYSCOLORCHANGE:
  case WM_THEMECHANGED:
  case WM_DWMCOLORIZATIONCOLORCHANGED:
    refresh_window_theme(h);
    return 0;
  case WM_ACTIVATE:
    if (LOWORD(wp) == WA_INACTIVE) {
      if (tablet.pressed)
        cancel_pointer(h);
      if (tablet.context)
        tablet.enable(tablet.context, FALSE);
    } else {
      wintab_open(h);
      if (tablet.context && tablet.enable(tablet.context, TRUE))
        tablet.overlap(tablet.context, TRUE);
    }
    break;
  case WM_DESTROY:
    KillTimer(h, WORK_TIMER);
    if (paint_window.window)
      DestroyWindow(paint_window.window);
    win32_hint_close();
    wintab_close(h);
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(h, m, wp, lp);
}

int view_win32(void) {
  LARGE_INTEGER frequency;
  if (QueryPerformanceFrequency(&frequency))
    pen_ms_per_tick = 1000.0 / frequency.QuadPart;
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  BOOL(WINAPI * set_dpi_awareness)(DPI_AWARENESS_CONTEXT) =
      (BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT))GetProcAddress(user32, "SetProcessDpiAwarenessContext");
  if (!set_dpi_awareness || !set_dpi_awareness(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
    SetProcessDPIAware();
  HINSTANCE inst = GetModuleHandleW(NULL);
  WNDCLASSEXW wc = {.cbSize = sizeof wc,
                    .style = CS_HREDRAW | CS_VREDRAW,
                    .lpfnWndProc = proc,
                    .hInstance = inst,
                    .hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IMTOOLS_APP_ICON)),
                    .hCursor = LoadCursorW(NULL, IDC_ARROW),
                    .lpszClassName = L"im"};
  if (!RegisterClassExW(&wc))
    return -1;
  int iw, ih, sw = GetSystemMetrics(SM_CXSCREEN) * 9 / 10, sh = GetSystemMetrics(SM_CYSCREEN) * 9 / 10;
  view_image_size(&iw, &ih);
  double s = (double)sw / iw < (double)sh / ih ? (double)sw / iw : (double)sh / ih;
  if (s > 1)
    s = 1;
  UINT(WINAPI * system_dpi)(void) = (UINT(WINAPI *)(void))GetProcAddress(user32, "GetDpiForSystem");
  UINT dpi = system_dpi ? system_dpi() : USER_DEFAULT_SCREEN_DPI;
  view_ui_scale((double)dpi / USER_DEFAULT_SCREEN_DPI);
  int min_w = MulDiv(320, dpi, USER_DEFAULT_SCREEN_DPI), min_h = MulDiv(200, dpi, USER_DEFAULT_SCREEN_DPI);
  RECT r = {0, 0, iw * s > min_w ? (LONG)(iw * s) : min_w, ih * s > min_h ? (LONG)(ih * s) : min_h};
  BOOL(WINAPI * adjust_window)(LPRECT, DWORD, BOOL, DWORD, UINT) =
      (BOOL(WINAPI *)(LPRECT, DWORD, BOOL, DWORD, UINT))GetProcAddress(user32, "AdjustWindowRectExForDpi");
  if (!adjust_window || !adjust_window(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi))
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
  HWND h = CreateWindowW(L"im", L"im", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                         r.bottom - r.top, NULL, NULL, inst, NULL);
  if (!h)
    return -1;
  win32_theme_open();
  view_theme_bind(refresh_window_theme, h);
  win32_hint_open(h);
  ShowWindow(h, SW_SHOW);
  wintab_init(h);
  BOOL(WINAPI * register_touchpad)(BOOL) =
      (BOOL(WINAPI *)(BOOL))GetProcAddress(user32, "RegisterTouchpadCapableThread");
  if (!register_touchpad)
    register_touchpad = (BOOL(WINAPI *)(BOOL))GetProcAddress(user32, MAKEINTRESOURCEA(2688));
  input_source = (BOOL(WINAPI *)(INPUT_MESSAGE_SOURCE *))GetProcAddress(user32, "GetCurrentInputMessageSource");
  // DefWindowProc turns registered touchpad gestures into identifiable wheel messages.
  BOOL touchpad = input_source && register_touchpad && register_touchpad(TRUE);
  // Foreground HID reports carry pressure during single-finger drags promoted to mouse messages.
  RAWINPUTDEVICE raw_pad = {PAD_DIGITIZER, PAD_USAGE, RIDEV_DEVNOTIFY, h};
  BOOL raw_registered = RegisterRawInputDevices(&raw_pad, 1, sizeof raw_pad);
  UpdateWindow(h);
  MSG msg;
  int status = 0;
  while ((status = GetMessageW(&msg, NULL, 0, 0)) > 0)
    TranslateMessage(&msg), DispatchMessageW(&msg);
  if (raw_registered) {
    raw_pad.dwFlags = RIDEV_REMOVE;
    raw_pad.hwndTarget = NULL;
    RegisterRawInputDevices(&raw_pad, 1, sizeof raw_pad);
  }
  pad_forget();
  free(pad.packet);
  pad.packet = NULL;
  pad.capacity = 0;
  view_theme_bind(NULL, NULL);
  win32_theme_close();
  if (touchpad)
    register_touchpad(FALSE);
  if (tablet.library) {
    if (tablet.context)
      wintab_close(h);
    FreeLibrary(tablet.library);
    memset(&tablet, 0, sizeof tablet);
  }
  input_source = NULL;
  free(pen_history);
  pen_history = NULL;
  pen_history_cap = 0;
  view_backing_close(&backing);
  free(fb);
  fb = NULL;
  cap = 0;
  return failed || !drawn || status < 0 ? -1 : 0;
}
