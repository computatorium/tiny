#ifndef IM_THEME_WIN32_H
#define IM_THEME_WIN32_H

#include <windows.h>
#include <dwmapi.h>
#include <roapi.h>
#include <string.h>
#include <winstring.h>
#include "theme.h"

typedef struct {
  BYTE a, r, g, b;
} win_ui_color;

enum { WIN_UI_BACKGROUND, WIN_UI_FOREGROUND, WIN_UI_ACCENT_DARK1 = 4, WIN_UI_ACCENT, WIN_UI_ACCENT_LIGHT1 };

// Define the public IUISettings3 ABI for MinGW headers that omit it.
typedef struct win_ui_settings win_ui_settings;
typedef struct {
  HRESULT(STDMETHODCALLTYPE *query)(win_ui_settings *, REFIID, void **);
  ULONG(STDMETHODCALLTYPE *add_ref)(win_ui_settings *);
  ULONG(STDMETHODCALLTYPE *release)(win_ui_settings *);
  HRESULT(STDMETHODCALLTYPE *get_iids)(win_ui_settings *, ULONG *, IID **);
  HRESULT(STDMETHODCALLTYPE *get_name)(win_ui_settings *, HSTRING *);
  HRESULT(STDMETHODCALLTYPE *get_trust)(win_ui_settings *, TrustLevel *);
  HRESULT(STDMETHODCALLTYPE *get_color)(win_ui_settings *, int, win_ui_color *);
} win_ui_settings_vtable;

struct win_ui_settings {
  const win_ui_settings_vtable *vtbl;
};

static struct {
  HMODULE dwm, combase;
  HRESULT(WINAPI *colorization)(DWORD *, BOOL *);
  HRESULT(WINAPI *set_window)(HWND, DWORD, LPCVOID, DWORD);
  void(WINAPI *uninitialize)(void);
  win_ui_settings *settings;
} win_theme_api;

static void win32_theme_open(void) {
  win_theme_api.dwm = LoadLibraryExW(L"dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (win_theme_api.dwm) {
    win_theme_api.colorization =
        (HRESULT(WINAPI *)(DWORD *, BOOL *))GetProcAddress(win_theme_api.dwm, "DwmGetColorizationColor");
    win_theme_api.set_window =
        (HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD))GetProcAddress(win_theme_api.dwm, "DwmSetWindowAttribute");
  }

  win_theme_api.combase = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!win_theme_api.combase)
    return;
  HRESULT(WINAPI * init)(RO_INIT_TYPE) =
      (HRESULT(WINAPI *)(RO_INIT_TYPE))GetProcAddress(win_theme_api.combase, "RoInitialize");
  void(WINAPI * uninit)(void) = (void(WINAPI *)(void))GetProcAddress(win_theme_api.combase, "RoUninitialize");
  HRESULT(WINAPI * activate)(HSTRING, IInspectable **) =
      (HRESULT(WINAPI *)(HSTRING, IInspectable **))GetProcAddress(win_theme_api.combase, "RoActivateInstance");
  HRESULT(WINAPI * string_ref)(PCWSTR, UINT32, HSTRING_HEADER *, HSTRING *) =
      (HRESULT(WINAPI *)(PCWSTR, UINT32, HSTRING_HEADER *, HSTRING *))GetProcAddress(win_theme_api.combase,
                                                                                     "WindowsCreateStringReference");
  if (!init || !uninit || !activate || !string_ref || FAILED(init(RO_INIT_SINGLETHREADED)))
    return;
  win_theme_api.uninitialize = uninit;

  static const GUID iid = {0x03021be4, 0x5254, 0x4781, {0x81, 0x94, 0x51, 0x68, 0xf7, 0xd0, 0x6d, 0x7b}};
  static const wchar_t name[] = L"Windows.UI.ViewManagement.UISettings";
  HSTRING_HEADER header;
  HSTRING runtime_class;
  IInspectable *instance;
  if (SUCCEEDED(string_ref(name, ARRAYSIZE(name) - 1, &header, &runtime_class)) &&
      SUCCEEDED(activate(runtime_class, &instance))) {
    instance->lpVtbl->QueryInterface(instance, &iid, (void **)&win_theme_api.settings);
    instance->lpVtbl->Release(instance);
  }
}

static void win32_theme_close(void) {
  if (win_theme_api.settings)
    win_theme_api.settings->vtbl->release(win_theme_api.settings);
  if (win_theme_api.uninitialize)
    win_theme_api.uninitialize();
  if (win_theme_api.combase)
    FreeLibrary(win_theme_api.combase);
  if (win_theme_api.dwm)
    FreeLibrary(win_theme_api.dwm);
  memset(&win_theme_api, 0, sizeof win_theme_api);
}

static int win32_theme_ui_color(int role, uint32_t *rgb) {
  win_ui_settings *settings = win_theme_api.settings;
  win_ui_color color;
  if (!settings || FAILED(settings->vtbl->get_color(settings, role, &color)))
    return 0;
  *rgb = (uint32_t)color.r << 16 | (uint32_t)color.g << 8 | color.b;
  return 1;
}

static uint32_t win32_theme_system_color(int role) {
  COLORREF color = GetSysColor(role);
  return (uint32_t)GetRValue(color) << 16 | (uint32_t)GetGValue(color) << 8 | GetBValue(color);
}

static int win32_theme_is_light(uint32_t rgb) {
  return 2 * ((rgb >> 16) & 255) + 5 * ((rgb >> 8) & 255) + (rgb & 255) > 8 * 128;
}

static int win32_theme_system_dark(int fg_available, uint32_t foreground) {
  DWORD light, size = sizeof light;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                   L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size) == ERROR_SUCCESS &&
      light <= 1)
    return !light;
  if (fg_available)
    return win32_theme_is_light(foreground);
  return !win32_theme_is_light(win32_theme_system_color(COLOR_WINDOW));
}

static ViewTheme win32_theme_resolve(void) {
  HIGHCONTRASTW contrast = {.cbSize = sizeof contrast};
  if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof contrast, &contrast, 0) &&
      (contrast.dwFlags & HCF_HIGHCONTRASTON)) {
    uint32_t background = win32_theme_system_color(COLOR_WINDOW);
    ViewTheme theme = view_theme_base(!win32_theme_is_light(background));
    theme.high_contrast = 1;
    theme.canvas = theme.panel = theme.control = theme.hover = background;
    theme.text = theme.border = win32_theme_system_color(COLOR_WINDOWTEXT);
    theme.muted = win32_theme_system_color(COLOR_GRAYTEXT);
    theme.accent = theme.selection = win32_theme_system_color(COLOR_HIGHLIGHT);
    theme.selection_text = win32_theme_system_color(COLOR_HIGHLIGHTTEXT);
    const int roles[] = {COLOR_HOTLIGHT, COLOR_BTNTEXT, COLOR_MENU, COLOR_MENUTEXT};
    for (unsigned i = 0; i < sizeof roles / sizeof *roles; i++)
      theme.swatch_extra[theme.extra_count++] = win32_theme_system_color(roles[i]);
    return theme;
  }

  uint32_t foreground = 0, background;
  int fg_available = win32_theme_ui_color(WIN_UI_FOREGROUND, &foreground);
  int system_dark = win32_theme_system_dark(fg_available, foreground);
  ViewAppearance mode = view_theme_mode();
  int dark = mode == VIEW_APPEARANCE_SYSTEM ? system_dark : mode == VIEW_APPEARANCE_DARK;
  ViewTheme theme = view_theme_base(dark);
  if (!dark && win32_theme_is_light(win32_theme_system_color(COLOR_WINDOW))) {
    theme.canvas = theme.control = win32_theme_system_color(COLOR_WINDOW);
    theme.panel = win32_theme_system_color(COLOR_BTNFACE);
    theme.text = win32_theme_system_color(COLOR_WINDOWTEXT);
    theme.muted = win32_theme_system_color(COLOR_GRAYTEXT);
    theme.border = win32_theme_system_color(COLOR_3DSHADOW);
  }
  if (fg_available && win32_theme_is_light(foreground) == dark)
    theme.text = foreground;
  if (win32_theme_ui_color(WIN_UI_BACKGROUND, &background) && win32_theme_is_light(background) != dark)
    theme.canvas = background;

  if (!win32_theme_ui_color(WIN_UI_ACCENT, &theme.accent)) {
    DWORD argb;
    BOOL opaque;
    theme.accent = win_theme_api.colorization && SUCCEEDED(win_theme_api.colorization(&argb, &opaque))
                       ? argb & 0xffffff
                       : win32_theme_system_color(COLOR_HOTLIGHT);
  }
  if (!win32_theme_ui_color(dark ? WIN_UI_ACCENT_LIGHT1 : WIN_UI_ACCENT_DARK1, &theme.selection))
    theme.selection = theme.accent;
  // These UIColorType values select AccentDark3, AccentDark2, AccentLight2 and AccentLight3.
  static const int accent_shades[] = {2, 3, 7, 8};
  for (unsigned i = 0; i < sizeof accent_shades / sizeof *accent_shades; i++) {
    uint32_t shade;
    if (win32_theme_ui_color(accent_shades[i], &shade))
      theme.swatch_extra[theme.extra_count++] = shade;
  }
  theme.selection_text = view_theme_ink(theme.selection);
  theme.hover = view_theme_mix(theme.control, theme.text, 9);
  return theme;
}

static COLORREF win32_theme_colorref(uint32_t rgb) { return RGB(rgb >> 16, rgb >> 8, rgb); }

static BOOL CALLBACK win32_theme_window(HWND window, LPARAM context) {
  HWND main = (HWND)context;
  if (window != main && GetAncestor(window, GA_ROOTOWNER) != main)
    return TRUE;

  const ViewTheme *theme = view_theme();
  if (win_theme_api.set_window) {
    BOOL dark = theme->dark && !theme->high_contrast;
    COLORREF caption = DWMWA_COLOR_DEFAULT, text = DWMWA_COLOR_DEFAULT;
    if (dark && view_theme_mode() == VIEW_APPEARANCE_DARK) {
      // Set caption colors explicitly for forced dark appearance because immersive mode follows the OS.
      caption = win32_theme_colorref(theme->panel);
      text = win32_theme_colorref(theme->text);
    }
    win_theme_api.set_window(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    win_theme_api.set_window(window, DWMWA_CAPTION_COLOR, &caption, sizeof caption);
    win_theme_api.set_window(window, DWMWA_TEXT_COLOR, &text, sizeof text);
  }
  RedrawWindow(window, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
  return TRUE;
}

static void win32_theme_refresh(HWND window) {
  static int refreshing;
  if (refreshing)
    return;
  refreshing = 1;
  ViewTheme theme = win32_theme_resolve();
  BOOL animate = TRUE;
  if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0))
    theme.reduced_motion = !animate;
  view_theme_publish(&theme);
  EnumThreadWindows(GetCurrentThreadId(), win32_theme_window, (LPARAM)window);
  refreshing = 0;
}

#endif
