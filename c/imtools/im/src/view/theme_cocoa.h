#ifndef IM_THEME_COCOA_H
#define IM_THEME_COCOA_H

#import <Cocoa/Cocoa.h>
#include "theme.h"
#include <math.h>

static uint32_t cocoa_theme_color(NSColor *color, uint32_t background, uint32_t fallback) {
  NSColor *rgb = [color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
  if (!rgb)
    return fallback;

  CGFloat r, g, b, a;
  [rgb getRed:&r green:&g blue:&b alpha:&a];
  CGFloat components[] = {r, g, b};
  uint32_t packed = 0;
  for (int c = 0; c < 3; c++) {
    unsigned shift = 8 * (2 - c);
    CGFloat bg = (background >> shift) & 255;
    CGFloat value = a * (255 * components[c]) + (1 - a) * bg;
    packed |= (uint32_t)lround(fmax(0, fmin(255, value))) << shift;
  }
  return packed;
}

static void cocoa_theme_resolve(ViewTheme *theme) {
  theme->canvas = cocoa_theme_color(NSColor.textBackgroundColor, theme->canvas, theme->canvas);
  theme->panel = cocoa_theme_color(NSColor.windowBackgroundColor, theme->panel, theme->panel);
  theme->control = cocoa_theme_color(NSColor.controlBackgroundColor, theme->panel, theme->control);
  theme->text = cocoa_theme_color(NSColor.labelColor, theme->panel, theme->text);
  theme->muted = cocoa_theme_color(NSColor.secondaryLabelColor, theme->panel, theme->muted);
  if (@available(macOS 10.14, *)) {
    theme->border = cocoa_theme_color(NSColor.separatorColor, theme->panel, theme->border);
    theme->accent = cocoa_theme_color(NSColor.controlAccentColor, theme->panel, theme->accent);
    theme->selection = cocoa_theme_color(NSColor.selectedContentBackgroundColor, theme->panel, theme->selection);
  } else {
    theme->border = cocoa_theme_color(NSColor.gridColor, theme->panel, theme->border);
    theme->accent = cocoa_theme_color(NSColor.keyboardFocusIndicatorColor, theme->panel, theme->accent);
    theme->selection = cocoa_theme_color(NSColor.selectedControlColor, theme->panel, theme->selection);
  }
  theme->selection_text =
      cocoa_theme_color(NSColor.alternateSelectedControlTextColor, theme->selection, theme->selection_text);
  theme->hover = view_theme_mix(theme->control, theme->text, theme->high_contrast ? 18 : 9);
  theme->red = cocoa_theme_color(NSColor.systemRedColor, theme->panel, theme->red);
  theme->orange = cocoa_theme_color(NSColor.systemOrangeColor, theme->panel, theme->orange);
  theme->yellow = cocoa_theme_color(NSColor.systemYellowColor, theme->panel, theme->yellow);
  theme->green = cocoa_theme_color(NSColor.systemGreenColor, theme->panel, theme->green);
  theme->blue = cocoa_theme_color(NSColor.systemBlueColor, theme->panel, theme->blue);
  theme->purple = cocoa_theme_color(NSColor.systemPurpleColor, theme->panel, theme->purple);
  theme->swatch_extra[theme->extra_count++] = cocoa_theme_color(NSColor.systemPinkColor, theme->panel, theme->red);
  theme->swatch_extra[theme->extra_count++] = cocoa_theme_color(NSColor.systemBrownColor, theme->panel, theme->orange);
  if (@available(macOS 10.15, *))
    theme->swatch_extra[theme->extra_count++] =
        cocoa_theme_color(NSColor.systemIndigoColor, theme->panel, theme->purple);
  if (@available(macOS 12.0, *))
    theme->swatch_extra[theme->extra_count++] = cocoa_theme_color(NSColor.systemMintColor, theme->panel, theme->green);
}

static void cocoa_theme_refresh(void *ctx) {
  static BOOL refreshing;
  if (refreshing)
    return;
  refreshing = YES;

  NSView *view = (__bridge NSView *)ctx;
  NSAppearance *appearance;
  BOOL dark = NO;
  if (@available(macOS 10.14, *)) {
    ViewAppearance mode = view_theme_mode();
    NSAppearanceName name = mode == VIEW_APPEARANCE_LIGHT  ? NSAppearanceNameAqua
                            : mode == VIEW_APPEARANCE_DARK ? NSAppearanceNameDarkAqua
                                                           : nil;
    if (name ? ![NSApp.appearance.name isEqualToString:name] : NSApp.appearance != nil)
      NSApp.appearance = name ? [NSAppearance appearanceNamed:name] : nil;

    appearance = view.effectiveAppearance;
    NSAppearance *appAppearance = NSApp.effectiveAppearance;
    // A deferred window can still report its previous appearance after the app changes.
    if (!view.appearance && !view.window.appearance && ![appearance.name isEqualToString:appAppearance.name])
      appearance = appAppearance;
    NSAppearanceName match =
        [appearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
    dark = [match isEqualToString:NSAppearanceNameDarkAqua];
  } else {
    appearance = view.effectiveAppearance;
  }

  __block ViewTheme theme = view_theme_base(dark);
  theme.high_contrast = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast;
  if (@available(macOS 10.12, *))
    theme.reduced_motion = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
  if (@available(macOS 11.0, *)) {
    [appearance performAsCurrentDrawingAppearance:^{
      cocoa_theme_resolve(&theme);
    }];
  } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSAppearance *previous = NSAppearance.currentAppearance;
    NSAppearance.currentAppearance = appearance;
    cocoa_theme_resolve(&theme);
    NSAppearance.currentAppearance = previous;
#pragma clang diagnostic pop
  }

  if (view_theme_publish(&theme)) {
    for (NSWindow *window in NSApp.windows)
      window.contentView.needsDisplay = YES;
  }
  refreshing = NO;
}

static NSArray *cocoa_theme_observe(NSView *view) {
  __weak NSView *observed = view;
  void (^update)(NSNotification *) = ^(NSNotification *notification) {
    (void)notification;
    NSView *live = observed;
    if (live)
      cocoa_theme_refresh((__bridge void *)live);
  };
  NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
  return @[
    [NSNotificationCenter.defaultCenter addObserverForName:NSSystemColorsDidChangeNotification
                                                    object:nil
                                                     queue:NSOperationQueue.mainQueue
                                                usingBlock:update],
    [workspace.notificationCenter addObserverForName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                                              object:workspace
                                               queue:NSOperationQueue.mainQueue
                                          usingBlock:update],
  ];
}

static void cocoa_theme_unobserve(NSArray *observers) {
  [NSNotificationCenter.defaultCenter removeObserver:observers[0]];
  [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:observers[1]];
}

#endif
