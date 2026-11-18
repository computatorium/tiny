#import <Cocoa/Cocoa.h>
#include <stdio.h>
#include <string.h>

@interface IMAppDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic) NSMutableSet<NSTask *> *viewers;
@property(nonatomic) BOOL receivedDocuments;
@property(nonatomic) BOOL showingPanel;
@end

@implementation IMAppDelegate

- (void)quitIfIdle {
  if (self.viewers.count == 0 && !self.showingPanel)
    [NSApp terminate:nil];
}

- (BOOL)openPaths:(NSArray<NSString *> *)paths {
  if (paths.count == 0)
    return NO;
  NSString *helper = [[[NSBundle mainBundle] executablePath] stringByDeletingLastPathComponent];
  helper = [helper stringByAppendingPathComponent:@"im"];
  NSTask *task = [[NSTask alloc] init];
  task.executableURL = [NSURL fileURLWithPath:helper];
  // Pass document paths as literal viewer arguments.
  task.arguments = [@[ @"v", @"--siblings", @"--" ] arrayByAddingObjectsFromArray:paths];
  __weak IMAppDelegate *delegate = self;
  task.terminationHandler = ^(NSTask *finished) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (finished.terminationStatus != 0) {
        NSAlert *alert = [[NSAlert alloc] init];
        NSString *name = paths.firstObject.lastPathComponent;
        alert.messageText = paths.count == 1 ? [NSString stringWithFormat:@"Could not open “%@”", name]
                                             : @"Could not open the selection";
        alert.informativeText = @"Choose another image or folder.";
        [alert addButtonWithTitle:@"Open Another…"];
        [alert addButtonWithTitle:@"Cancel"];
        [NSApp activateIgnoringOtherApps:YES];
        if ([alert runModal] == NSAlertFirstButtonReturn) {
          NSURL *url = [NSURL fileURLWithPath:paths.firstObject];
          [delegate chooseDocumentsInDirectory:url.URLByDeletingLastPathComponent];
        }
      }
      [delegate.viewers removeObject:finished];
      [delegate quitIfIdle];
    });
  };
  NSError *error = nil;
  [self.viewers addObject:task];
  if (![task launchAndReturnError:&error]) {
    [self.viewers removeObject:task];
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Could not start the im viewer";
    alert.informativeText = error.localizedDescription;
    [NSApp activateIgnoringOtherApps:YES];
    [alert runModal];
    return NO;
  }
  return YES;
}

- (void)chooseDocumentsInDirectory:(NSURL *)directory {
  if (self.showingPanel || NSApp.modalWindow)
    return;
  self.showingPanel = YES;
  NSOpenPanel *panel = [NSOpenPanel openPanel];
  panel.message = @"Choose images to open or a folder to browse.";
  panel.canChooseDirectories = YES;
  panel.allowsMultipleSelection = YES;
  if (directory)
    panel.directoryURL = directory;
  // The chooser accepts every file because optional codecs can recognize additional formats.
  [NSApp activateIgnoringOtherApps:YES];
  if ([panel runModal] == NSModalResponseOK) {
    NSMutableArray<NSString *> *paths = [NSMutableArray array];
    for (NSURL *url in panel.URLs)
      [paths addObject:url.path];
    [self openPaths:paths];
  }
  self.showingPanel = NO;
  [self quitIfIdle];
}

- (void)openDocument:(id)sender {
  (void)sender;
  [self chooseDocumentsInDirectory:nil];
}

- (void)application:(NSApplication *)application openFiles:(NSArray<NSString *> *)paths {
  self.receivedDocuments = YES;
  BOOL opened = [self openPaths:paths];
  [application replyToOpenOrPrint:opened ? NSApplicationDelegateReplySuccess : NSApplicationDelegateReplyFailure];
  if (!opened)
    [self quitIfIdle];
}

- (BOOL)applicationShouldHandleReopen:(NSApplication *)application hasVisibleWindows:(BOOL)visible {
  (void)application;
  (void)visible;
  [self openDocument:nil];
  return NO;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
  (void)notification;
  // Finder delivers initial document events before this notification.
  dispatch_async(dispatch_get_main_queue(), ^{
    if (!self.receivedDocuments)
      [self openDocument:nil];
  });
}
@end

int main(int argc, char **argv) {
  if (argc > 1) {
    bool help = !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help");
    bool version = !strcmp(argv[1], "-V") || !strcmp(argv[1], "--version");
    if (help || version) {
      if (argc != 2)
        return fputs("im-launcher: help/version takes no additional arguments\n", stderr), 2;
      if (version)
        return puts("im-launcher 1.0"), 0;
      return puts("Usage: im-launcher [-h | --help | -V | --version]\n"
                  "Start im.app and choose images to open.\n"
                  "For command-line options, run im --help."),
             0;
    }
  }
  @autoreleasepool {
    NSApplication *app = [NSApplication sharedApplication];
    [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
    IMAppDelegate *delegate = [[IMAppDelegate alloc] init];
    delegate.viewers = [NSMutableSet set];
    app.delegate = delegate;

    [app run];
  }
  return 0;
}
