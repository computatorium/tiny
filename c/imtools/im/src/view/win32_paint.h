#ifndef IM_WIN32_PAINT_H
#define IM_WIN32_PAINT_H

static struct {
  HWND window, grab;
  POINT start, offset;
  UINT dpi;
  UINT32 pen_pointer;
  DWORD pen_end_time;
  int moved, contact;
  uint32_t *pixels;
  size_t capacity;
} paint_window;

static void key_from(HWND owner, HWND source, int command, POINT point);
static void win32_char(HWND owner, HWND source, WPARAM wp);
static void win32_context(HWND owner, HWND source, LPARAM position);
static void redraw(HWND owner);
static void win32_wheel(HWND source, HWND owner, UINT message, WPARAM wp, POINT p);
static void win32_hint_clear(HWND source);
static void win32_hint_update(HWND source, POINT p);
static void win32_hint_show(HWND source);
static int duplicate_pen_mouse(void);
static LRESULT CALLBACK paint_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

static const DWORD paint_style = WS_POPUP | WS_CAPTION | WS_SYSMENU, paint_ex_style = WS_EX_TOOLWINDOW;

static UINT paint_dpi(HWND h) {
  UINT(WINAPI * get)(HWND) = (UINT(WINAPI *)(HWND))GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
  UINT window_dpi = get ? get(h) : 0;
  if (window_dpi)
    return window_dpi;
  HDC dc = GetDC(h);
  int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : USER_DEFAULT_SCREEN_DPI;
  if (dc)
    ReleaseDC(h, dc);
  return dpi > 0 ? (UINT)dpi : USER_DEFAULT_SCREEN_DPI;
}

static RECT paint_frame(int width, int height, UINT dpi) {
  RECT r = {0, 0, width, height};
  BOOL(WINAPI * adjust)(LPRECT, DWORD, BOOL, DWORD, UINT) =
      (BOOL(WINAPI *)(LPRECT, DWORD, BOOL, DWORD, UINT))GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                                                       "AdjustWindowRectExForDpi");
  if (!adjust || !adjust(&r, paint_style, FALSE, paint_ex_style, dpi))
    AdjustWindowRectEx(&r, paint_style, FALSE, paint_ex_style);
  return r;
}

static int paint_open(HWND owner) {
  if (!view_paint_visible())
    return 0;
  if (paint_window.window)
    return 1;
  HINSTANCE instance = GetModuleHandleW(NULL);
  WNDCLASSW wc = {.lpfnWndProc = paint_proc,
                  .hInstance = instance,
                  .hCursor = LoadCursorW(NULL, IDC_ARROW),
                  .lpszClassName = L"im.Paint"};
  if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    return 0;
  paint_window.dpi = paint_dpi(owner);
  double scale = (double)paint_window.dpi / USER_DEFAULT_SCREEN_DPI;
  MONITORINFO mi = {.cbSize = sizeof mi};
  if (!GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi))
    return 0;
  int width = (int)fmin(720 * scale, mi.rcWork.right - mi.rcWork.left - 32 * scale);
  int height = view_paint_height(width, scale);
  if (width <= 0 || height <= 0)
    return 0;
  RECT frame, r = paint_frame(width, height, paint_window.dpi);
  if (!GetWindowRect(owner, &frame))
    return 0;
  width = r.right - r.left;
  height = r.bottom - r.top;
  int x = (int)fmax(mi.rcWork.left, fmin(frame.left + 24 * scale, mi.rcWork.right - width));
  int y = (int)fmax(mi.rcWork.top, fmin(frame.bottom - height / 2, mi.rcWork.bottom - height));
  HWND panel = CreateWindowExW(paint_ex_style, wc.lpszClassName, L"Paint", paint_style, x, y, width, height, owner,
                               NULL, instance, NULL);
  if (!panel)
    return 0;
  paint_window.window = panel;
  view_paint_set_detached(1);
  win32_theme_window(panel, (LPARAM)owner);
  ShowWindow(panel, SW_SHOWNOACTIVATE);
  return 1;
}

static void paint_stop_drag(void) {
  paint_window.grab = NULL;
  paint_window.moved = 0;
  view_paint_drop_hint(0);
}

static void paint_sync_visibility(HWND owner) {
  HWND panel = paint_window.window;
  if (!panel)
    return;
  int visible = view_paint_visible() && IsWindowVisible(owner) && !IsIconic(owner);
  RECT client;
  if (visible && GetClientRect(panel, &client)) {
    int height = view_paint_height(client.right, (double)paint_window.dpi / USER_DEFAULT_SCREEN_DPI);
    if (height > 0 && height != client.bottom) {
      RECT frame;
      MONITORINFO monitor = {.cbSize = sizeof monitor};
      if (GetWindowRect(panel, &frame) &&
          GetMonitorInfoW(MonitorFromWindow(panel, MONITOR_DEFAULTTONEAREST), &monitor)) {
        height += frame.bottom - frame.top - client.bottom;
        int y = (int)fmax(monitor.rcWork.top, fmin(frame.top, monitor.rcWork.bottom - height));
        SetWindowPos(panel, NULL, frame.left, y, frame.right - frame.left, height, SWP_NOZORDER | SWP_NOACTIVATE);
      }
    }
  }
  if (visible && !IsWindowVisible(panel)) {
    ShowWindow(panel, SW_SHOWNOACTIVATE);
  } else if (!visible && IsWindowVisible(panel)) {
    win32_hint_clear(panel);
    paint_stop_drag();
    paint_window.contact = 0;
    if (paint_window.pen_pointer)
      paint_window.pen_end_time = (DWORD)GetMessageTime();
    paint_window.pen_pointer = 0;
    view_paint_pointer(VIEW_POINTER_CANCEL, 0, 0);
    if (GetCapture() == panel)
      ReleaseCapture();
    ShowWindow(panel, SW_HIDE);
  }
}

static void paint_close(HWND owner) {
  HWND panel = paint_window.window;
  paint_stop_drag();
  if (panel)
    DestroyWindow(panel);
  redraw(owner);
}

enum { PAINT_GRIP_NONE, PAINT_GRIP_HANDLED, PAINT_GRIP_TOGGLE };

static int paint_grip(HWND h, int phase, POINT p) {
  int from_panel = h == paint_window.window;
  if (phase == VIEW_POINTER_DOWN || phase == VIEW_POINTER_PAN_DOWN) {
    if (paint_window.grab || view_paint_detached() != from_panel || !view_paint_grip(p.x, p.y) ||
        !ClientToScreen(h, &p))
      return PAINT_GRIP_NONE;
    paint_window.grab = h;
    paint_window.start = p;
    return PAINT_GRIP_HANDLED;
  }
  if (paint_window.grab != h)
    return PAINT_GRIP_NONE;
  int click = phase == VIEW_POINTER_UP && view_paint_grip(p.x, p.y);
  if (phase == VIEW_POINTER_CANCEL || !ClientToScreen(h, &p)) {
    paint_stop_drag();
    return PAINT_GRIP_HANDLED;
  }
  HWND owner = from_panel ? GetWindow(h, GW_OWNER) : h;
  int up = phase == VIEW_POINTER_UP;
  if (!paint_window.moved) {
    if (up || (abs((int)(p.x - paint_window.start.x)) < GetSystemMetrics(SM_CXDRAG) &&
               abs((int)(p.y - paint_window.start.y)) < GetSystemMetrics(SM_CYDRAG))) {
      if (up)
        paint_stop_drag();
      return click ? PAINT_GRIP_TOGGLE : PAINT_GRIP_HANDLED;
    }
    if (!paint_open(owner)) {
      paint_stop_drag();
      return PAINT_GRIP_HANDLED;
    }
    RECT frame;
    if (!GetWindowRect(paint_window.window, &frame)) {
      paint_stop_drag();
      return PAINT_GRIP_HANDLED;
    }
    if (from_panel) {
      paint_window.offset = (POINT){paint_window.start.x - frame.left, paint_window.start.y - frame.top};
    } else {
      paint_window.offset = (POINT){(frame.right - frame.left) / 2, (frame.bottom - frame.top) / 2};
    }
    paint_window.moved = 1;
  }
  SetWindowPos(paint_window.window, NULL, p.x - paint_window.offset.x, p.y - paint_window.offset.y, 0, 0,
               SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
  int dock = ScreenToClient(owner, &p) && view_paint_dock_target(p.x, p.y);
  view_paint_drop_hint(dock);
  if (up) {
    paint_stop_drag();
    if (dock)
      paint_close(owner);
  }
  return PAINT_GRIP_HANDLED;
}

static void paint_panel_sample(HWND panel, HWND owner, int phase, POINT p) {
  int grip = paint_grip(panel, phase, p), command = 0;
  if (grip == PAINT_GRIP_TOGGLE)
    command = K_PAINT_DOCK;
  else if (grip == PAINT_GRIP_NONE)
    command = view_paint_pointer(phase, p.x, p.y);
  if (command)
    key_from(owner, panel, command, p);
  redraw(owner);
}

static int paint_panel_pen(HWND panel, HWND owner, UINT message, WPARAM wp, LPARAM lp) {
  UINT32 id = GET_POINTERID_WPARAM(wp);
  POINTER_INPUT_TYPE type;
  if (message == WM_POINTERCAPTURECHANGED && paint_window.pen_pointer != id)
    return 0;
  if (paint_window.pen_pointer != id && (!GetPointerType(id, &type) || type != PT_PEN))
    return 0;
  if (paint_window.contact || (paint_window.pen_pointer && paint_window.pen_pointer != id))
    return 1;
  POINTER_PEN_INFO info;
  POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
  if (GetPointerPenInfo(id, &info))
    p = info.pointerInfo.ptPixelLocation;
  ScreenToClient(panel, &p);
  int cancel = message == WM_POINTERCAPTURECHANGED || IS_POINTER_CANCELED_WPARAM(wp) ||
               (message == WM_POINTERUPDATE && !IS_POINTER_INCONTACT_WPARAM(wp));
  if (paint_window.pen_pointer == id && (cancel || message == WM_POINTERUP)) {
    paint_window.pen_pointer = 0;
    paint_window.pen_end_time = (DWORD)GetMessageTime();
    paint_panel_sample(panel, owner, cancel ? VIEW_POINTER_CANCEL : VIEW_POINTER_UP, p);
  } else if (message == WM_POINTERDOWN) {
    win32_hint_clear(panel);
    paint_window.pen_pointer = id;
    paint_panel_sample(panel, owner, VIEW_POINTER_DOWN, p);
  } else if (paint_window.pen_pointer == id && message == WM_POINTERUPDATE) {
    paint_panel_sample(panel, owner, VIEW_POINTER_MOVE, p);
  } else if (!paint_window.pen_pointer) {
    if (message == WM_POINTERLEAVE) {
      win32_hint_clear(panel);
      p = (POINT){-1, -1};
    } else if (!IS_POINTER_INCONTACT_WPARAM(wp))
      win32_hint_update(panel, p);
    if (view_paint_hover(p.x, p.y))
      InvalidateRect(panel, NULL, FALSE);
  }
  return 1;
}

static LRESULT CALLBACK paint_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  HWND owner = GetWindow(h, GW_OWNER);
  POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
  switch (msg) {
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    if (IsRectEmpty(&ps.rcPaint)) {
      EndPaint(h, &ps);
      return 0;
    }
    RECT r = {0};
    GetClientRect(h, &r);
    int w = r.right, ht = r.bottom;
    int copied = 0;
    if (w > 0 && ht > 0 && !view_framebuffer(&paint_window.pixels, &paint_window.capacity, w, ht)) {
      view_paint_render(paint_window.pixels, w, ht, (double)paint_window.dpi / USER_DEFAULT_SCREEN_DPI);
      BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -ht, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0, 0, 0, 0}}};
      copied =
          SetDIBitsToDevice(dc, 0, 0, (DWORD)w, (DWORD)ht, 0, 0, 0, (UINT)ht, paint_window.pixels, &bi, DIB_RGB_COLORS);
    }
    EndPaint(h, &ps);
    if (!copied)
      paint_close(owner);
    return 0;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_TIMER:
    if (wp == HINT_TIMER) {
      win32_hint_show(h);
      return 0;
    }
    break;
  case WM_DPICHANGED: {
    win32_hint_clear(h);
    UINT dpi = LOWORD(wp);
    if (!dpi)
      return 0;
    if (paint_window.moved && paint_window.dpi) {
      paint_window.offset.x = MulDiv(paint_window.offset.x, dpi, paint_window.dpi);
      paint_window.offset.y = MulDiv(paint_window.offset.y, dpi, paint_window.dpi);
    }
    paint_window.dpi = dpi;
    const RECT *r = (const RECT *)lp;
    RECT chrome = paint_frame(0, 0, paint_window.dpi);
    int width = r->right - r->left, height = r->bottom - r->top;
    int content_height =
        view_paint_height(width - (chrome.right - chrome.left), (double)paint_window.dpi / USER_DEFAULT_SCREEN_DPI);
    if (content_height > 0)
      height = content_height + chrome.bottom - chrome.top;
    SetWindowPos(h, NULL, r->left, r->top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(h, NULL, FALSE);
    return 0;
  }
  case WM_POINTERDOWN:
  case WM_POINTERUP:
  case WM_POINTERENTER:
  case WM_POINTERLEAVE:
  case WM_POINTERUPDATE:
  case WM_POINTERCAPTURECHANGED:
    if (paint_panel_pen(h, owner, msg, wp, lp))
      return 0;
    break;
  case WM_LBUTTONDOWN:
    if (paint_window.pen_pointer || duplicate_pen_mouse())
      return 0;
    win32_hint_clear(h);
    paint_window.contact = 1;
    SetCapture(h);
    paint_panel_sample(h, owner, VIEW_POINTER_DOWN, p);
    return 0;
  case WM_MOUSEMOVE: {
    if (duplicate_pen_mouse())
      return 0;
    TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, h, 0};
    TrackMouseEvent(&track);
    if (paint_window.contact)
      paint_panel_sample(h, owner, VIEW_POINTER_MOVE, p);
    else {
      win32_hint_update(h, p);
      if (view_paint_hover(p.x, p.y))
        InvalidateRect(h, NULL, FALSE);
    }
    return 0;
  }
  case WM_LBUTTONUP: {
    if (!paint_window.contact || duplicate_pen_mouse())
      return 0;
    paint_window.contact = 0;
    if (GetCapture() == h)
      ReleaseCapture();
    paint_panel_sample(h, owner, VIEW_POINTER_UP, p);
    return 0;
  }
  case WM_MOUSELEAVE:
    win32_hint_clear(h);
    if (view_paint_hover(-1, -1))
      InvalidateRect(h, NULL, FALSE);
    return 0;
  case WM_MOUSEWHEEL:
  case WM_MOUSEHWHEEL:
    win32_hint_clear(h);
    win32_wheel(h, owner, msg, wp, p);
    return 0;
  case WM_CAPTURECHANGED:
    if (paint_window.contact) {
      paint_window.contact = 0;
      paint_panel_sample(h, owner, VIEW_POINTER_CANCEL, p);
    }
    return 0;
  case WM_CANCELMODE:
  case WM_KILLFOCUS:
    win32_hint_clear(h);
    if (paint_window.contact || paint_window.pen_pointer) {
      paint_window.contact = 0;
      paint_window.pen_pointer = 0;
      paint_window.pen_end_time = (DWORD)GetMessageTime();
      paint_panel_sample(h, owner, VIEW_POINTER_CANCEL, p);
      if (GetCapture() == h)
        ReleaseCapture();
    }
    break;
  case WM_CHAR:
    win32_char(owner, h, wp);
    return 0;
  case WM_CONTEXTMENU: {
    RECT r;
    if (lp == (LPARAM)-1 || (ScreenToClient(h, &p) && GetClientRect(h, &r) && PtInRect(&r, p))) {
      win32_context(owner, h, lp);
      return 0;
    }
    break;
  }
  case WM_KEYDOWN:
    if (wp == VK_APPS || (wp == VK_F10 && GetKeyState(VK_SHIFT) < 0)) {
      win32_context(owner, h, (LPARAM)-1);
      return 0;
    }
    return SendMessageW(owner, msg, wp, lp);
  case WM_CLOSE:
    paint_close(owner);
    return 0;
  case WM_DESTROY:
    win32_hint_clear(h);
    paint_stop_drag();
    paint_window.window = NULL;
    paint_window.contact = 0;
    paint_window.pen_pointer = 0;
    free(paint_window.pixels);
    paint_window.pixels = NULL;
    paint_window.capacity = 0;
    view_paint_set_detached(0);
    return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}
#endif
