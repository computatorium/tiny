#include "menu.h"
#include "brush_preview.h"
#include "paintbar.h"
#include "theme_cocoa.h"
#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "im_icon.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failed, drawn;

static void release_region_pixels(void *info, const void *data, size_t size) {
  (void)info;
  (void)size;
  free((void *)data);
}

static CGImageRef bitmap_region(CGContextRef bitmap, size_t x, size_t y, size_t w, size_t h) {
  size_t width = CGBitmapContextGetWidth(bitmap), height = CGBitmapContextGetHeight(bitmap);
  if (!w || !h || x >= width || y >= height || w > width - x || h > height - y)
    return NULL;
  size_t stride = CGBitmapContextGetBytesPerRow(bitmap), row_bytes = w * sizeof(uint32_t);
  const char *row = (const char *)CGBitmapContextGetData(bitmap) + y * stride + x * sizeof(uint32_t);
  char *pixels = malloc(row_bytes * h);
  if (!pixels)
    return NULL;
  for (size_t j = 0; j < h; j++)
    memcpy(pixels + j * row_bytes, row + j * stride, row_bytes);
  CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, pixels, row_bytes * h, release_region_pixels);
  if (!provider) {
    free(pixels);
    return NULL;
  }
  CGImageRef image =
      CGImageCreate(w, h, 8, 32, row_bytes, CGBitmapContextGetColorSpace(bitmap), CGBitmapContextGetBitmapInfo(bitmap),
                    provider, NULL, false, kCGRenderingIntentDefault);
  CGDataProviderRelease(provider);
  return image;
}

static NSImage *brush_preview_image(int kind, CGFloat scale) {
  const NSSize pointSize = {54, 19};
  scale = fmax(1, fmin(4, scale));
  int w = (int)lround(pointSize.width * scale), h = (int)lround(pointSize.height * scale);
  size_t stride = (size_t)w * sizeof(uint32_t), bytes = stride * h;
  uint32_t *pixels = malloc(bytes);
  if (!pixels)
    return nil;
  uint32_t background = view_theme()->panel, rgba = view_brush_color();
  for (size_t i = 0; i < (size_t)w * h; i++)
    pixels[i] = background;
  view_brush_preview(pixels, w, 0, 0, w, h, kind, view_brush_size(), rgba, background, scale);
  CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, pixels, bytes, release_region_pixels);
  if (!provider) {
    free(pixels);
    return nil;
  }
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGImageRef image =
      space ? CGImageCreate(w, h, 8, 32, stride, space, kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little,
                            provider, NULL, false, kCGRenderingIntentDefault)
            : NULL;
  NSImage *preview = image ? [[NSImage alloc] initWithCGImage:image size:pointSize] : nil;
  if (image)
    CGImageRelease(image);
  if (space)
    CGColorSpaceRelease(space);
  CGDataProviderRelease(provider);
  return preview;
}

@interface IMView : NSView <NSWindowDelegate, NSOpenSavePanelDelegate, NSMenuDelegate>
@property(nonatomic, weak) IMView *document;
- (void)performKey:(int)key;
@end

@interface IMPaintAction : NSAccessibilityElement
@property(nonatomic, weak) IMView *owner;
@property(nonatomic) int key;
@end
@implementation IMPaintAction
- (BOOL)accessibilityPerformPress {
  IMView *owner = self.owner;
  if (!owner || !self.accessibilityEnabled)
    return NO;
  [owner performKey:self.key];
  return YES;
}
@end

@implementation IMView {
  CGContextRef bitmap;
  ViewBacking backing;
  BOOL scrollZoom;
  BOOL pressed, tabletStroke, trackpadStroke, restoreCoalescing;
  NSUInteger tabletDevice;
  NSEvent *earlyPressure;
  NSPoint pointerPosition;
  NSTimer *workTimer;
  NSTrackingArea *hoverArea;
  NSPanel *paintPanel;
  NSColorPanel *brushColorPanel;
  BOOL addingSwatch;
  BOOL gripDown, movingPanel;
  NSPoint gripStart, panelOffset;
  IMPaintAction *paintActions[2];
  NSToolTipTag paintTips[2];
  NSRect paintTipFrames[2];
}
- (void)fail {
  failed = 1;
  [NSApp stop:nil];
  // Wake the run loop because AppKit checks the stop request after dispatching an event.
  NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                     location:NSZeroPoint
                                modifierFlags:0
                                    timestamp:0
                                 windowNumber:0
                                      context:nil
                                      subtype:0
                                        data1:0
                                        data2:0];
  [NSApp postEvent:wake atStart:YES];
}
- (BOOL)acceptsFirstResponder {
  return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event {
  if (self.document)
    return YES;
  NSPoint p = [self at:event];
  return view_controls_over(p.x, p.y);
}
- (NSRect)canvasInBacking {
  return [self convertRectToBacking:[self backingAlignedRect:self.bounds options:NSAlignAllEdgesNearest]];
}
- (NSRect)viewRectForDeviceRect:(ViewRect)r {
  NSRect b = [self canvasInBacking];
  return [self convertRectFromBacking:NSMakeRect(NSMinX(b) + r.x, NSMaxY(b) - r.y - r.h, r.w, r.h)];
}
- (void)updatePaintHints {
  ViewRect grip = {0}, picker = {0};
  BOOL floating = self.document != nil;
  if (view_paint_visible() && floating == !!view_paint_detached()) {
    paintbar_grip_rect(&grip.x, &grip.y, &grip.w, &grip.h);
    view_brush_anchor(floating, -1, -1, &picker);
  }
  const ViewRect rects[] = {grip, picker};
  const int keys[] = {K_PAINT_DOCK, K_BRUSH_PICKER};
  for (int i = 0; i < 2; i++) {
    ViewRect r = rects[i];
    const char *hint = r.w > 0 && r.h > 0 ? paintbar_hint(r.x + r.w * .5, r.y + r.h * .5) : NULL;
    NSString *label = hint ? @(hint) : @"";
    NSRect box = hint ? [self viewRectForDeviceRect:r] : NSZeroRect;
    IMPaintAction *action = paintActions[i];
    const struct view_menu_item *brush = i ? view_menu_find(K_BRUSH_TYPE_BASE + view_brush_type()) : NULL;
    if (action && brush)
      action.accessibilityValue = @(brush->label);
    if (action && NSEqualRects(box, paintTipFrames[i]) && [action.accessibilityLabel isEqualToString:label])
      continue;
    if (paintTips[i]) {
      [self removeToolTip:paintTips[i]];
      paintTips[i] = 0;
    }
    if (!action && hint) {
      action = [IMPaintAction new];
      action.owner = self;
      action.key = keys[i];
      action.accessibilityRole = i ? NSAccessibilityPopUpButtonRole : NSAccessibilityButtonRole;
      action.accessibilityElement = YES;
      action.accessibilityParent = self;
      paintActions[i] = action;
    }
    action.accessibilityLabel = label;
    action.accessibilityValue = brush ? @(brush->label) : nil;
    action.accessibilityEnabled = hint != NULL;
    action.accessibilityFrameInParentSpace = box;
    paintTipFrames[i] = box;
    if (hint)
      paintTips[i] = [self addToolTipRect:box owner:action.accessibilityLabel userData:NULL];
  }
}
- (NSArray *)accessibilityChildren {
  NSMutableArray *children = [super.accessibilityChildren mutableCopy] ?: [NSMutableArray new];
  for (int i = 0; i < 2; i++)
    if (paintActions[i].accessibilityEnabled)
      [children addObject:paintActions[i]];
  return children;
}
- (void)invalidateRegions:(const ViewRect *)damage count:(int)count {
  NSRect backingRect = [self canvasInBacking];
  for (int i = 0; i < count; i++) {
    ViewRect r = damage[i];
    NSRect region = NSMakeRect(NSMinX(backingRect) + r.x, NSMaxY(backingRect) - r.y - r.h, r.w, r.h);
    [self setNeedsDisplayInRect:[self convertRectFromBacking:region]];
  }
}
- (void)workTick:(NSTimer *)timer {
  int changed = view_work_changed();
  if (changed == VIEW_WORK_NOTICE) {
    ViewRect damage[VIEW_DAMAGE_MAX];
    int count = view_notice_damage(&backing.rendered, damage);
    if (count < 0)
      self.needsDisplay = YES;
    else
      [self invalidateRegions:damage count:count];
  } else if (changed)
    self.needsDisplay = YES;
  if (!view_work_pending()) {
    [timer invalidate];
    workTimer = nil;
  }
}
- (void)updateTitle {
  NSString *title = [NSString stringWithUTF8String:view_title()] ?: @"im";
  if (![self.window.title isEqualToString:title])
    self.window.title = title;
}
- (void)refreshChangedRegions {
  [self syncPaintPanel];
  NSRect b = [self canvasInBacking];
  if (b.size.width > INT_MAX || b.size.height > INT_MAX || b.size.width < 1 || b.size.height < 1) {
    self.needsDisplay = YES;
    return;
  }
  view_ui_scale(self.window.backingScaleFactor);
  ViewRect damage[VIEW_DAMAGE_MAX];
  int count = view_current_damage(&backing.rendered, (int)b.size.width, (int)b.size.height, damage);
  [self invalidateRegions:damage count:count];
  if (!count)
    [self updateTitle];
}
- (BOOL)drawBitmapInBacking:(NSRect)bounds context:(CGContextRef)c {
  const NSRect *dirtyRects;
  NSInteger count;
  [self getRectsBeingDrawn:&dirtyRects count:&count];
  BOOL partial = count > 0;
  for (NSInteger i = 0; i < count; i++) {
    NSRect region = NSIntersectionRect(bounds, NSIntegralRect([self convertRectToBacking:dirtyRects[i]]));
    if (NSIsEmptyRect(region))
      continue;
    if (NSEqualRects(region, bounds)) {
      partial = NO;
      break;
    }
    size_t x = (size_t)lround(NSMinX(region) - NSMinX(bounds));
    size_t y = (size_t)lround(NSMaxY(bounds) - NSMaxY(region));
    CGImageRef image = bitmap_region(bitmap, x, y, (size_t)NSWidth(region), (size_t)NSHeight(region));
    if (!image) {
      partial = NO;
      break;
    }
    CGContextDrawImage(c, [self convertRectFromBacking:region], image);
    CGImageRelease(image);
  }
  if (partial)
    return YES;
  CGImageRef image = CGBitmapContextCreateImage(bitmap);
  if (!image)
    return NO;
  CGContextDrawImage(c, [self convertRectFromBacking:bounds], image);
  CGImageRelease(image);
  return YES;
}
- (void)drawRect:(NSRect)dirty {
  (void)dirty;
  NSRect b = [self canvasInBacking];
  if (b.size.width > INT_MAX || b.size.height > INT_MAX) {
    [self fail];
    return;
  }
  int w = (int)b.size.width, h = (int)b.size.height;
  if (w < 1 || h < 1)
    return;
  if (!view_framebuffer_bytes(w, h)) {
    [self fail];
    return;
  }
  if (!bitmap || CGBitmapContextGetWidth(bitmap) != (size_t)w || CGBitmapContextGetHeight(bitmap) != (size_t)h) {
    if (bitmap)
      CGContextRelease(bitmap);
    backing.scene = 0;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    bitmap = cs ? CGBitmapContextCreate(NULL, w, h, 8, (size_t)w * 4, cs,
                                        kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little)
                : NULL;
    if (cs)
      CGColorSpaceRelease(cs);
    if (!bitmap) {
      [self fail];
      return;
    }
  }
  double scale = self.window.backingScaleFactor;
  if (self.document)
    view_paint_render(CGBitmapContextGetData(bitmap), w, h, scale);
  else {
    view_ui_scale(scale);
    view_render_backing(&backing, CGBitmapContextGetData(bitmap), w, h);
  }
  [self updatePaintHints];
  if (!self.document && view_work_pending() && !workTimer) {
    workTimer = [NSTimer timerWithTimeInterval:VIEW_WORK_TICK_MS / 1000.0
                                        target:self
                                      selector:@selector(workTick:)
                                      userInfo:nil
                                       repeats:YES];
    [NSRunLoop.mainRunLoop addTimer:workTimer forMode:NSRunLoopCommonModes];
  }
  CGContextRef c = NSGraphicsContext.currentContext.CGContext;
  CGContextSetInterpolationQuality(c, kCGInterpolationNone);
  if (![self drawBitmapInBacking:b context:c]) {
    [self fail];
    return;
  }
  if (self.document)
    return;
  [self updateTitle];
  drawn = 1;
  view_ready();
}
- (void)dealloc {
  view_backing_close(&backing);
  [workTimer invalidate];
  if (bitmap)
    CGContextRelease(bitmap);
}
- (void)command:(id)sender {
  [self performKey:(int)[sender tag]];
}
- (void)syncPaintPanel {
  if (addingSwatch && !view_paint_visible())
    [brushColorPanel close];
  if (!paintPanel)
    return;
  IMView *tools = (IMView *)paintPanel.contentView;
  if (view_paint_detached() && view_paint_visible()) {
    CGFloat scale = fmax(1, paintPanel.backingScaleFactor), width = NSWidth(tools.bounds);
    CGFloat height = ceil(view_paint_height((int)lround(width * scale), scale) / scale);
    if (height > 0 && height != NSHeight(tools.bounds)) {
      [paintPanel setContentSize:NSMakeSize(width, height)];
      [paintPanel setFrame:[paintPanel constrainFrameRect:paintPanel.frame toScreen:paintPanel.screen] display:NO];
    }
    if (paintPanel.parentWindow != self.window)
      [self.window addChildWindow:paintPanel ordered:NSWindowAbove];
    if (!paintPanel.visible && self.window.visible && !self.window.miniaturized)
      [paintPanel orderFront:nil];
  } else if (paintPanel.parentWindow || paintPanel.visible) {
    [tools endPointer];
    tools->gripDown = tools->movingPanel = NO;
    view_paint_pointer(VIEW_POINTER_CANCEL, -1, -1);
    view_paint_drop_hint(0);
    [paintPanel.parentWindow removeChildWindow:paintPanel];
    [paintPanel orderOut:nil];
    [tools updatePaintHints];
  }
}
- (void)refreshPaint {
  IMView *doc = self.document ?: self;
  [doc syncPaintPanel];
  doc.needsDisplay = YES;
  doc->paintPanel.contentView.needsDisplay = YES;
}
- (void)setPaintDetached:(BOOL)detached near:(NSPoint)point {
  if (detached == view_paint_detached())
    return;
  if (detached) {
    NSScreen *screen = self.window.screen ?: NSScreen.mainScreen;
    for (NSScreen *candidate in NSScreen.screens)
      if (NSPointInRect(point, candidate.frame))
        screen = candidate;
    CGFloat scale = screen.backingScaleFactor, w = fmin(760, NSWidth(screen.visibleFrame));
    CGFloat h = ceil(view_paint_height((int)lround(w * scale), scale) / scale);
    if (!paintPanel) {
      NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskUtilityWindow | NSWindowStyleMaskClosable |
                                NSWindowStyleMaskNonactivatingPanel;
      paintPanel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, w, h)
                                              styleMask:style
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
      IMView *tools = [[IMView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
      if (!paintPanel || !tools)
        return;
      tools.document = self;
      paintPanel.contentView = tools;
      paintPanel.delegate = tools;
      paintPanel.title = @"Paint";
      paintPanel.releasedWhenClosed = NO;
      paintPanel.becomesKeyOnlyIfNeeded = YES;
      paintPanel.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary;
    }
    [paintPanel setContentSize:NSMakeSize(w, h)];
    NSRect frame = paintPanel.frame;
    frame.origin = NSMakePoint(point.x - 12, point.y - h / 2);
    [paintPanel setFrame:[paintPanel constrainFrameRect:frame toScreen:screen] display:NO];
    view_paint_set_detached(1);
  } else {
    view_paint_set_detached(0);
  }
  [self refreshPaint];
}
- (void)copyImage {
  uint8_t *bytes = NULL;
  size_t size = 0;
  if (!view_copy_png(&bytes, &size)) {
    NSData *png = [NSData dataWithBytesNoCopy:bytes length:size freeWhenDone:YES];
    NSPasteboardItem *item = [NSPasteboardItem new];
    if ([item setData:png forType:NSPasteboardTypePNG]) {
      NSData *tiff = [NSBitmapImageRep imageRepWithData:png].TIFFRepresentation;
      if (tiff)
        [item setData:tiff forType:NSPasteboardTypeTIFF];
      NSPasteboard *pasteboard = NSPasteboard.generalPasteboard;
      [pasteboard clearContents];
      if ([pasteboard writeObjects:@[ item ]]) {
        view_copy_status(1);
        return;
      }
    }
  }
  NSAlert *alert = [NSAlert new];
  alert.messageText = @"Could not copy image";
  [alert runModal];
  view_copy_status(0);
}
- (uint32_t)colorByte:(CGFloat)value {
  return (uint32_t)lround(fmax(0, fmin(1, value)) * 255);
}
- (void)setBrushColor:(NSColorPanel *)panel {
  NSColor *color = [panel.color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
  if (color) {
    uint32_t r = [self colorByte:color.redComponent], g = [self colorByte:color.greenComponent];
    uint32_t b = [self colorByte:color.blueComponent], a = [self colorByte:color.alphaComponent];
    view_color_accept(r << 24 | g << 16 | b << 8 | a);
    [self refreshPaint];
  }
}
- (void)confirmSwatch:(id)sender {
  (void)sender;
  if (!addingSwatch)
    return;
  [self setBrushColor:brushColorPanel];
  [brushColorPanel close];
}
- (void)cancelSwatch:(id)sender {
  (void)sender;
  [brushColorPanel close];
}
- (void)chooseBrushColor:(int)command {
  BOOL add = command == K_PALETTE_PICK_ADD || command == K_PALETTE_EDIT;
  uint32_t rgba = view_color_initial();
  NSColorPanel *panel = brushColorPanel = NSColorPanel.sharedColorPanel;
  panel.delegate = self;
  panel.releasedWhenClosed = NO;
  addingSwatch = add;
  panel.title = @(view_color_title());
  panel.showsAlpha = YES;
  panel.continuous = !add;
  [panel setAction:NULL];
  [panel setTarget:nil];
  panel.color = [NSColor colorWithSRGBRed:(rgba >> 24) / 255.0
                                    green:((rgba >> 16) & 255) / 255.0
                                     blue:((rgba >> 8) & 255) / 255.0
                                    alpha:(rgba & 255) / 255.0];
  if (add) {
    NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancelSwatch:)];
    NSButton *confirm = [NSButton buttonWithTitle:command == K_PALETTE_EDIT ? @"Save Swatch" : @"Add Swatch"
                                           target:self
                                           action:@selector(confirmSwatch:)];
    cancel.keyEquivalent = @"\033";
    confirm.keyEquivalent = @"\r";
    NSStackView *actions = [NSStackView stackViewWithViews:@[ cancel, confirm ]];
    actions.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    actions.edgeInsets = NSEdgeInsetsMake(5, 8, 5, 8);
    actions.spacing = 8;
    actions.frame = NSMakeRect(0, 0, 208, 34);
    panel.accessoryView = actions;
  } else {
    panel.accessoryView = nil;
    [panel setTarget:self];
    [panel setAction:@selector(setBrushColor:)];
  }
  if (add)
    [panel makeKeyAndOrderFront:nil];
  else
    [panel orderFront:nil];
}
- (void)exportCollision {
  NSAlert *alert = [NSAlert new];
  alert.messageText = @"A file already exists at that location";
  alert.informativeText = @"Choose a new name or folder for the export.";
  [alert runModal];
}
- (NSString *)panel:(NSSavePanel *)panel userEnteredFilename:(NSString *)name confirmed:(BOOL)confirmed {
  if (!confirmed)
    return name;
  NSString *extension = @(view_export_extension());
  NSString *candidate = name;
  NSString *suffix = name.pathExtension;
  if (!suffix.length && ![name hasSuffix:@"."])
    candidate = [name stringByAppendingPathExtension:extension];
  else if ([suffix caseInsensitiveCompare:extension] != NSOrderedSame) {
    NSAlert *alert = [NSAlert new];
    alert.messageText = [NSString stringWithFormat:@"Enter a name ending in .%@", extension];
    [alert runModal];
    return nil;
  }
  NSURL *url = [panel.directoryURL URLByAppendingPathComponent:candidate];
  const char *path = url.fileSystemRepresentation;
  struct stat info;
  if (path && !lstat(path, &info)) {
    [self exportCollision];
    return nil;
  }
  return candidate;
}
- (void)exportImage {
  NSString *extension = @(view_export_extension());
  NSSavePanel *panel = [NSSavePanel savePanel];
  panel.delegate = self;
  panel.title = [NSString stringWithFormat:@"Export %@", extension.uppercaseString];
  panel.nameFieldStringValue = [@"edited" stringByAppendingPathExtension:extension];
  if (@available(macOS 11.0, *)) {
    UTType *type = [UTType typeWithFilenameExtension:extension];
    if (type)
      panel.allowedContentTypes = @[ type ];
  } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    panel.allowedFileTypes = @[ extension ];
#pragma clang diagnostic pop
  }
  while ([panel runModal] == NSModalResponseOK) {
    NSURL *url = panel.URL;
    if (!view_export(url.fileSystemRepresentation))
      break;
    if (errno == EEXIST) {
      [self exportCollision];
      panel.directoryURL = url.URLByDeletingLastPathComponent;
      panel.nameFieldStringValue = url.lastPathComponent;
      continue;
    }
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"Export failed";
    alert.informativeText = @(view_status());
    [alert runModal];
    break;
  }
}
- (void)performKey:(int)k {
  [self performKey:k event:nil];
}
- (void)performKey:(int)k event:(NSEvent *)event {
  IMView *doc = self.document ?: self;
  if (doc->brushColorPanel.visible && (k == K_PALETTE_ADD_MENU || k == K_PALETTE_EDIT || k == K_PALETTE_PICK_ADD ||
                                       k == K_PALETTE_SAMPLE_EDIT || k == K_PALETTE_SAMPLE_ADD))
    [doc->brushColorPanel close];
  int r = view_key(k);
  if (r == VIEW_ADD_MENU) {
    ViewRect a;
    if (view_add_anchor(self.document != nil, &a)) {
      NSRect bounds = [self viewRectForDeviceRect:a];
      NSMenu *menu = [self menuForPage:VIEW_MENU_ADD_SWATCH title:@"Add Swatch" launcher:nil];
      [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(NSMinX(bounds), NSMinY(bounds)) inView:self];
    }
    return;
  }
  if (r == VIEW_BRUSH_PICKER) {
    [doc refreshPaint];
    IMView *host = !event && doc->paintPanel.visible ? (IMView *)doc->paintPanel.contentView : self;
    [host showBrushPicker:event];
    return;
  }
  if (r < 0)
    [NSApp terminate:nil];
  if (r == VIEW_EXPORT)
    [doc exportImage];
  else if (r == VIEW_COPY)
    [doc copyImage];
  else if (r == VIEW_BRUSH_COLOR)
    [doc chooseBrushColor:k];
  else if (r == VIEW_PAINT_DOCK) {
    NSRect frame = doc.window.frame;
    [doc setPaintDetached:!view_paint_detached() near:NSMakePoint(NSMinX(frame) + 18, NSMinY(frame) + 95)];
  } else if (r == VIEW_HELP) {
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"im Help";
    alert.informativeText = @(view_help());
    [alert runModal];
  } else if (r == VIEW_FULLSCREEN)
    [doc.window toggleFullScreen:nil];
  if (r == 1 && view_restore_key(k)) {
    [doc refreshChangedRegions];
    doc->paintPanel.contentView.needsDisplay = YES;
  } else if (r > 0) {
    [doc refreshPaint];
  }
}
- (void)populateMenu:(NSMenu *)menu page:(enum view_menu_page)page launcher:(NSURL *)launcher {
  if (page == VIEW_MENU_FILE && launcher) {
    NSMenuItem *open = [menu addItemWithTitle:@"Open…" action:@selector(openDocument:) keyEquivalent:@"o"];
    open.target = self;
    open.representedObject = launcher;
    [menu addItem:NSMenuItem.separatorItem];
  }
  const struct view_menu_group *group = view_menu_group(page);
  for (size_t i = 0; i < group->count; i++) {
    const struct view_menu_item *action = &group->items[i];
    if (action->submenu) {
      NSString *name = @(action->label);
      NSMenuItem *item = [menu addItemWithTitle:name action:NULL keyEquivalent:@""];
      item.tag = action->submenu;
      item.submenu = [self menuForPage:action->submenu title:name launcher:launcher];
      continue;
    }
    unichar ch = action->key;
    NSEventModifierFlags modifiers = 0;
    switch (action->key) {
    case K_COPY:
      ch = 'c';
      modifiers = NSEventModifierFlagCommand;
      break;
    case K_REDO:
      ch = 'Z';
      modifiers = NSEventModifierFlagCommand | NSEventModifierFlagShift;
      break;
    case K_UNDO:
      ch = 'z';
      modifiers = NSEventModifierFlagCommand;
      break;
    case K_BRUSH_COLOR:
      ch = 'g';
      break;
    case K_BRUSH_PICKER:
      ch = 0;
      break;
    case K_HOME:
      ch = NSHomeFunctionKey;
      break;
    case K_END:
      ch = NSEndFunctionKey;
      break;
    case 's':
      modifiers = NSEventModifierFlagCommand;
      break;
    }
    NSString *shortcut =
        ch && action->shortcut && *action->shortcut ? [NSString stringWithCharacters:&ch length:1] : @"";
    NSMenuItem *item = [menu addItemWithTitle:@(action->label) action:@selector(command:) keyEquivalent:shortcut];
    item.target = self;
    item.tag = action->key;
    item.keyEquivalentModifierMask = modifiers;
  }
}
- (NSMenu *)menuForPage:(enum view_menu_page)page title:(NSString *)title launcher:(NSURL *)launcher {
  NSMenu *menu = [[NSMenu alloc] initWithTitle:title];
  [self populateMenu:menu page:page launcher:launcher];
  if (page == VIEW_MENU_BLUR_RADIUS || page == VIEW_MENU_COLOR_COUNT || page == VIEW_MENU_COLOR_STRENGTH ||
      page == VIEW_MENU_BRUSH_TYPE)
    menu.delegate = self;
  return menu;
}
- (void)updateBrushPicker:(NSMenu *)menu {
  menu.showsStateColumn = YES;
  for (NSMenuItem *item in menu.itemArray) {
    int kind = (int)item.tag - K_BRUSH_TYPE_BASE;
    item.image = brush_preview_image(kind, self.window.backingScaleFactor);
    item.state = kind == view_brush_type() ? NSControlStateValueOn : NSControlStateValueOff;
  }
}
- (NSMenu *)brushPickerMenu {
  NSMenu *menu = [self menuForPage:VIEW_MENU_BRUSH_TYPE title:@"Brush Type" launcher:nil];
  [self updateBrushPicker:menu];
  return menu;
}
- (void)showBrushPicker:(NSEvent *)event {
  [self displayIfNeeded];
  NSPoint pointer = event ? [self at:event] : NSMakePoint(-1, -1);
  ViewRect anchor;
  NSPoint location = event ? [self convertPoint:event.locationInWindow fromView:nil]
                           : NSMakePoint(NSMinX(self.bounds) + 16, NSMinY(self.bounds) + 20);
  if (view_brush_anchor(self.document != nil, pointer.x, pointer.y, &anchor)) {
    NSRect rect = [self viewRectForDeviceRect:anchor];
    location = NSMakePoint(NSMinX(rect), NSMinY(rect));
  }
  [[self brushPickerMenu] popUpMenuPositioningItem:nil atLocation:location inView:self];
}
- (void)menuNeedsUpdate:(NSMenu *)menu {
  NSMenu *parent = menu.supermenu;
  NSInteger index = [parent indexOfItemWithSubmenu:menu];
  if (!parent || index < 0)
    return;
  enum view_menu_page page = (enum view_menu_page)[parent itemAtIndex:index].tag;
  if (page == VIEW_MENU_BRUSH_TYPE) {
    [self updateBrushPicker:menu];
    return;
  }
  const struct view_menu_group *group = view_menu_group(page);
  if ((size_t)menu.numberOfItems == group->count) {
    size_t i = 0;
    for (; i < group->count; i++) {
      NSMenuItem *item = [menu itemAtIndex:(NSInteger)i];
      if (item.tag != group->items[i].key || ![item.title isEqualToString:@(group->items[i].label)])
        break;
    }
    if (i == group->count)
      return;
  }
  [menu removeAllItems];
  [self populateMenu:menu page:page launcher:nil];
}
- (NSMenu *)toolsMenu {
  return [self menuForPage:VIEW_MENU_TOOLS title:@"" launcher:nil];
}
- (void)removeHelpCommandsFrom:(NSMenu *)menu {
  for (NSMenuItem *item in menu.itemArray) {
    if (item.action == @selector(command:) && item.tag == '?')
      [menu removeItem:item];
    else if (item.submenu)
      [self removeHelpCommandsFrom:item.submenu];
  }
}
- (NSMenu *)mainMenuForLauncher:(NSURL *)launcher {
  NSMenu *bar = [self menuForPage:VIEW_MENU_TOOLS title:@"" launcher:launcher];
  [self removeHelpCommandsFrom:bar];
  NSMenuItem *item = [bar insertItemWithTitle:@"" action:nil keyEquivalent:@"" atIndex:0];
  item.submenu = [NSMenu new];
  [item.submenu addItemWithTitle:@"Quit im" action:@selector(terminate:) keyEquivalent:@"q"];
  NSMenuItem *help = [bar addItemWithTitle:@"Help" action:nil keyEquivalent:@""];
  help.submenu = [[NSMenu alloc] initWithTitle:@"Help"];
  NSMenuItem *imHelp = [help.submenu addItemWithTitle:@"im Help" action:@selector(command:) keyEquivalent:@"?"];
  imHelp.target = self;
  imHelp.tag = '?';
  imHelp.keyEquivalentModifierMask = 0;
  return bar;
}
- (void)openDocument:(NSMenuItem *)item {
  [NSWorkspace.sharedWorkspace openURL:item.representedObject];
}
- (BOOL)validateMenuItem:(NSMenuItem *)item {
  if (item.action == @selector(openDocument:))
    return NSApp.modalWindow == nil;
  const struct view_menu_item *action = view_menu_find((int)item.tag);
  if (action)
    item.state = view_menu_checked(action) ? NSControlStateValueOn : NSControlStateValueOff;
  return NSApp.modalWindow == nil && view_menu_enabled((int)item.tag);
}
- (NSMenu *)menuForEvent:(NSEvent *)e {
  [self cancelPointer];
  NSPoint p = [self at:e];
  if (view_paint_context(self.document != nil, p.x, p.y))
    return [self menuForPage:VIEW_MENU_SWATCH title:@"Swatch" launcher:nil];
  return [self toolsMenu];
}
- (void)keyDown:(NSEvent *)e {
  int k = 0;
  switch (e.keyCode) {
  case 123:
    k = K_LEFT;
    break;
  case 124:
    k = K_RIGHT;
    break;
  case 125:
    k = K_DOWN;
    break;
  case 126:
    k = K_UP;
    break;
  case 115:
    k = K_HOME;
    break;
  case 119:
    k = K_END;
    break;
  case 76:
    k = '\r';
    break;
  case 48:
    if (!view_paint_visible() || (e.modifierFlags & (NSEventModifierFlagShift | NSEventModifierFlagControl |
                                                     NSEventModifierFlagOption | NSEventModifierFlagCommand))) {
      [super keyDown:e];
      return;
    }
    k = '\t';
    break;
  default:
    if (e.characters.length)
      k = [e.characters characterAtIndex:0];
  }
  if (e.modifierFlags & NSEventModifierFlagCommand) {
    NSString *chars = e.charactersIgnoringModifiers.lowercaseString;
    if ([chars isEqualToString:@"s"])
      k = 's';
    else if ([chars isEqualToString:@"z"])
      k = e.modifierFlags & NSEventModifierFlagShift ? K_REDO : K_UNDO;
    else if ([chars isEqualToString:@"c"])
      k = K_COPY;
    else {
      [super keyDown:e];
      return;
    }
  }
  [self performKey:k];
}
- (NSPoint)devicePoint:(NSPoint)inWindow {
  NSRect b = [self canvasInBacking];
  if (!self.document) {
    view_ui_scale(self.window.backingScaleFactor);
    if (b.size.width <= INT_MAX && b.size.height <= INT_MAX)
      view_resize((int)b.size.width, (int)b.size.height);
  }
  NSPoint p = [self convertPointToBacking:[self convertPoint:inWindow fromView:nil]];
  return NSMakePoint(p.x - b.origin.x, NSMaxY(b) - p.y);
}
- (NSPoint)at:(NSEvent *)e {
  return [self devicePoint:e.locationInWindow];
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (hoverArea)
    [self removeTrackingArea:hoverArea];
  hoverArea = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                           options:NSTrackingActiveInActiveApp | NSTrackingInVisibleRect |
                                                   NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited
                                             owner:self
                                          userInfo:nil];
  [self addTrackingArea:hoverArea];
}
- (void)hoverAt:(NSPoint)p {
  if (self.document) {
    if (view_paint_hover(p.x, p.y))
      self.needsDisplay = YES;
    return;
  }
  ViewRect damage[VIEW_DAMAGE_MAX];
  int count = view_hover_damage(p.x, p.y, damage);
  [self invalidateRegions:damage count:count];
}
- (void)mouseMoved:(NSEvent *)e {
  if (e.subtype == NSEventSubtypeTabletProximity) {
    [self tabletProximity:e];
    return;
  }
  [self hoverAt:[self at:e]];
}
- (void)mouseExited:(NSEvent *)e {
  (void)e;
  [self hoverAt:NSMakePoint(-1, -1)];
}
- (void)pointer:(NSEvent *)e at:(NSPoint)p phase:(int)phase pressure:(double)pressure {
  int command = self.document ? view_paint_pointer(phase, p.x, p.y)
                              : view_pointer_sample(phase, p.x, p.y, e.timestamp * 1000, pressure);
  if (command) {
    if (command == K_BRUSH_PICKER && phase == VIEW_POINTER_UP)
      [self endPointer];
    [self performKey:command event:e];
  }
  if (self.document) {
    self.needsDisplay = YES;
    [self.document refreshChangedRegions];
  } else {
    [self refreshChangedRegions];
  }
}
- (BOOL)moveGrip:(NSEvent *)e finish:(BOOL)finish {
  if (!gripDown)
    return NO;
  IMView *doc = self.document ?: self;
  if (!view_paint_visible()) {
    gripDown = movingPanel = NO;
    view_paint_drop_hint(0);
    return YES;
  }
  NSPoint point = [self.window convertPointToScreen:e.locationInWindow];
  BOOL pastGrip = hypot(point.x - gripStart.x, point.y - gripStart.y) >= 4;
  if (!movingPanel && pastGrip) {
    if (!view_paint_detached())
      [doc setPaintDetached:YES near:point];
    if (!view_paint_detached()) {
      if (finish)
        gripDown = NO;
      return YES;
    }
    NSPoint origin = doc->paintPanel.frame.origin;
    NSPoint anchor = self.document ? gripStart : point;
    panelOffset = NSMakePoint(origin.x - anchor.x, origin.y - anchor.y);
    movingPanel = YES;
  }
  if (movingPanel) {
    NSPoint p = [doc devicePoint:[doc.window convertPointFromScreen:point]];
    BOOL dock = view_paint_dock_target(p.x, p.y);
    view_paint_drop_hint(dock && !finish);
    [doc->paintPanel setFrameOrigin:NSMakePoint(point.x + panelOffset.x, point.y + panelOffset.y)];
    if (finish && dock)
      [doc setPaintDetached:NO near:point];
    doc.needsDisplay = YES;
  }
  if (finish && !movingPanel && !pastGrip) {
    NSPoint p = [self at:e];
    if (view_paint_visible() && view_paint_grip(p.x, p.y))
      [doc setPaintDetached:!view_paint_detached() near:point];
  }
  if (finish)
    gripDown = movingPanel = NO;
  return YES;
}
- (BOOL)ownsPointer:(NSEvent *)e {
  BOOL tablet = e.subtype == NSEventSubtypeTabletPoint;
  return pressed && tablet == tabletStroke && (!tablet || e.deviceID == tabletDevice);
}
- (void)mouseDown:(NSEvent *)e {
  if (e.subtype == NSEventSubtypeTabletProximity) {
    [self tabletProximity:e];
    return;
  }
  if (pressed)
    return;
  pointerPosition = [self at:e];
  if (!!self.document == view_paint_detached() && view_paint_grip(pointerPosition.x, pointerPosition.y)) {
    gripStart = [self.window convertPointToScreen:e.locationInWindow];
    gripDown = YES;
    return;
  }
  pressed = YES;
  tabletStroke = e.subtype == NSEventSubtypeTabletPoint;
  if (tabletStroke)
    tabletDevice = e.deviceID;
  trackpadStroke = !tabletStroke && !self.document && (e.associatedEventsMask & NSEventMaskPressure);
  if (view_tool() == VIEW_TOOL_BRUSH && NSEvent.mouseCoalescingEnabled) {
    restoreCoalescing = YES;
    NSEvent.mouseCoalescingEnabled = NO;
  }
  int phase = e.modifierFlags & NSEventModifierFlagOption ? VIEW_POINTER_PAN_DOWN : VIEW_POINTER_DOWN;
  double pressure = tabletStroke ? e.pressure : -1;
  if (phase == VIEW_POINTER_DOWN && trackpadStroke) {
    phase = VIEW_POINTER_PRESSURE_DOWN;
    if (earlyPressure && fabs(e.timestamp - earlyPressure.timestamp) <= .024)
      pressure = earlyPressure.pressure;
  }
  earlyPressure = nil;
  [self pointer:e at:pointerPosition phase:phase pressure:pressure];
}
- (void)mouseDragged:(NSEvent *)e {
  if ([self moveGrip:e finish:NO])
    return;
  if (e.subtype == NSEventSubtypeTabletProximity) {
    [self tabletProximity:e];
    return;
  }
  if ([self ownsPointer:e]) {
    pointerPosition = [self at:e];
    [self pointer:e at:pointerPosition phase:VIEW_POINTER_MOVE pressure:tabletStroke ? e.pressure : -1];
  }
}
- (void)tabletPoint:(NSEvent *)e {
  if (pressed && tabletStroke && tabletDevice == e.deviceID) {
    pointerPosition = [self at:e];
    [self pointer:e at:pointerPosition phase:VIEW_POINTER_MOVE pressure:e.pressure];
  }
}
- (void)tabletProximity:(NSEvent *)e {
  if (pressed && tabletStroke && tabletDevice == e.deviceID && !e.enteringProximity)
    [self cancelPointer];
}
- (void)pressureChangeWithEvent:(NSEvent *)e {
  BOOL primary = e.stage == 1 && !(e.phase & (NSEventPhaseEnded | NSEventPhaseCancelled));
  if (!pressed) {
    earlyPressure = primary ? e : nil;
    return;
  }
  if (!trackpadStroke || !primary)
    return;
  // Force Touch pressure arrives on a separate stream from cursor movement.
  [self pointer:e at:pointerPosition phase:VIEW_POINTER_MOVE pressure:e.pressure];
}
- (void)endPointer {
  pressed = NO;
  earlyPressure = nil;
  if (restoreCoalescing) {
    NSEvent.mouseCoalescingEnabled = YES;
    restoreCoalescing = NO;
  }
}
- (void)cancelPointer {
  [self endPointer];
  if (gripDown) {
    gripDown = movingPanel = NO;
    view_paint_drop_hint(0);
    [self refreshPaint];
  }
  if (self.document) {
    view_paint_pointer(VIEW_POINTER_CANCEL, -1, -1);
    self.needsDisplay = YES;
  } else {
    view_pointer(VIEW_POINTER_CANCEL, 0, 0);
    [self refreshChangedRegions];
  }
}
- (void)mouseUp:(NSEvent *)e {
  if ([self moveGrip:e finish:YES])
    return;
  if (e.subtype == NSEventSubtypeTabletProximity) {
    [self tabletProximity:e];
    return;
  }
  if (![self ownsPointer:e])
    return;
  [self pointer:e at:[self at:e] phase:VIEW_POINTER_UP pressure:tabletStroke ? e.pressure : -1];
  [self endPointer];
}
- (void)windowDidChangeBackingProperties:(NSNotification *)n {
  (void)n;
  self.needsDisplay = YES;
}
- (void)viewDidChangeEffectiveAppearance {
  [super viewDidChangeEffectiveAppearance];
  if (!self.document && self.window.contentView == self)
    cocoa_theme_refresh((__bridge void *)self);
  self.needsDisplay = YES;
}
- (void)windowDidResignKey:(NSNotification *)n {
  if (n.object == self.window)
    [self cancelPointer];
}
- (void)scrollWheel:(NSEvent *)e {
  BOOL precise = e.hasPreciseScrollingDeltas;
  BOOL zoom = !precise || (e.modifierFlags & NSEventModifierFlagControl);
  if (e.phase & (NSEventPhaseMayBegin | NSEventPhaseCancelled))
    return;
  if (precise && (e.phase & NSEventPhaseBegan))
    scrollZoom = zoom;
  if (e.momentumPhase != NSEventPhaseNone) {
    if (scrollZoom)
      return;
    zoom = NO;
  } else if (precise && e.phase != NSEventPhaseNone)
    zoom = scrollZoom;
  double dx = e.scrollingDeltaX, dy = e.scrollingDeltaY;
  if (dy == 0 && (zoom || dx == 0))
    return;
  NSPoint p = [self at:e];
  double steps = dx ? -dx : -dy;
  if (self.document) {
    if (view_paint_scroll(p.x, p.y, precise ? steps / 28 : steps))
      [self refreshPaint];
    return;
  }
  if (view_controls_scroll(p.x, p.y, precise ? steps / 28 : steps)) {
    self.needsDisplay = YES;
    return;
  }
  if (zoom)
    view_zoom(pow(1.25, precise ? dy / 40 : dy), p.x, p.y);
  else {
    CGFloat deviceScale = self.window.backingScaleFactor;
    view_drag(dx * deviceScale, dy * deviceScale);
  }
  self.needsDisplay = YES;
}
- (void)magnifyWithEvent:(NSEvent *)e {
  if (self.document || (e.phase & NSEventPhaseCancelled) || e.magnification == 0)
    return;
  NSPoint p = [self at:e];
  view_zoom(1 + e.magnification, p.x, p.y);
  self.needsDisplay = YES;
}
- (BOOL)windowShouldClose:(NSWindow *)window {
  (void)window;
  if (!self.document)
    return YES;
  [self.document setPaintDetached:NO near:NSZeroPoint];
  return NO;
}
- (void)windowWillClose:(NSNotification *)n {
  if (n.object == brushColorPanel) {
    brushColorPanel.accessoryView = nil;
    [brushColorPanel setTarget:nil];
    [brushColorPanel setAction:NULL];
    addingSwatch = NO;
    view_color_cancel();
    return;
  }
  if (n.object != self.window || self.document)
    return;
  if (brushColorPanel.visible)
    [brushColorPanel close];
  [self cancelPointer];
  [workTimer invalidate];
  workTimer = nil;
  [NSApp terminate:nil];
}
@end

int view_cocoa(void) {
  // A process without a GUI login may have no session dictionary.
  CFDictionaryRef session = CGSessionCopyCurrentDictionary();
  if (!session)
    return -1;
  CFRelease(session);
  @autoreleasepool {
    [NSApplication sharedApplication];
    NSApp.activationPolicy = NSApplicationActivationPolicyRegular;
    if (![NSBundle.mainBundle.bundleIdentifier isEqualToString:@"org.imtools.im"]) {
      NSData *icon = [NSData dataWithBytesNoCopy:(void *)imtools_icon length:sizeof imtools_icon freeWhenDone:NO];
      NSApp.applicationIconImage = [[NSImage alloc] initWithData:icon];
    }
    NSScreen *display = NSScreen.mainScreen;
    if (!display)
      return -1;
    NSRect screen = display.visibleFrame;
    CGFloat px = display.backingScaleFactor;
    int iw, ih;
    view_image_size(&iw, &ih);
    double s = fmin(1, fmin(screen.size.width * .9 / (iw / px), screen.size.height * .9 / (ih / px)));
    NSRect r = NSMakeRect(0, 0, fmax(320, iw / px * s), fmax(200, ih / px * s));
    NSWindow *w = [[NSWindow alloc] initWithContentRect:r
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                        NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    if (!w)
      return -1;
    w.releasedWhenClosed = NO;
    IMView *v = [[IMView alloc] initWithFrame:r];
    if (!v) {
      [w close];
      return -1;
    }
    v.pressureConfiguration =
        [[NSPressureConfiguration alloc] initWithPressureBehavior:NSPressureBehaviorPrimaryGeneric];
    NSRunningApplication *parent = [NSRunningApplication runningApplicationWithProcessIdentifier:getppid()];
    NSURL *launcher = [parent.bundleIdentifier isEqualToString:@"org.imtools.im"] ? parent.bundleURL : nil;
    NSMenu *menu = [v mainMenuForLauncher:launcher];
    NSApp.mainMenu = menu;
    NSApp.helpMenu = [menu itemWithTitle:@"Help"].submenu;
    w.contentView = v;
    w.delegate = v;
    NSArray *themeObservers = cocoa_theme_observe(v);
    view_theme_bind(cocoa_theme_refresh, (__bridge void *)v);
    [w makeFirstResponder:v];
    [w center];
    [w makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    // AppKit can defer the first draw until the event loop starts.
    if (!failed)
      [NSApp run];
    view_theme_bind(NULL, NULL);
    cocoa_theme_unobserve(themeObservers);
    w.delegate = nil;
    [w close];
  }
  return failed || !drawn ? -1 : 0;
}
