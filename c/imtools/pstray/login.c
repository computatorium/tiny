#ifdef __linux__
#define _GNU_SOURCE
#endif
#include "login.h"
#include <stdbool.h>

#define LOGIN_ID "org.imtools.pstray"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

static const wchar_t run_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t value_name[] = L"org.imtools.pstray";
static const wchar_t command_end[] = L"\" --pstray-login";

static LoginState read_registration(HKEY key) {
  wchar_t value[261];
  DWORD type, bytes = sizeof value;
  LONG result = RegQueryValueExW(key, value_name, NULL, &type, (BYTE *)value, &bytes);
  if (result == ERROR_FILE_NOT_FOUND)
    return LOGIN_OFF;
  if (result == ERROR_MORE_DATA)
    return LOGIN_CONFLICT;
  if (result != ERROR_SUCCESS)
    return LOGIN_ERROR;
  if (type != REG_SZ || bytes % sizeof *value || bytes <= sizeof command_end + 4 * sizeof *value)
    return LOGIN_CONFLICT;
  size_t end = (bytes - sizeof command_end) / sizeof *value;
  bool absolute = (value[2] == L':' && value[3] == L'\\') || (value[1] == L'\\' && value[2] == L'\\');
  return absolute && value[0] == L'"' && !wmemchr(value, 0, end) && !wmemchr(value + 1, L'"', end - 1) &&
                 !wmemcmp(value + end, command_end, sizeof command_end / sizeof *command_end)
             ? LOGIN_ON
             : LOGIN_CONFLICT;
}

static LoginState registry_registration(LoginRequest request) {
  HKEY key;
  REGSAM access = KEY_QUERY_VALUE | (request == LOGIN_STATUS ? 0 : KEY_SET_VALUE);
  LONG result = RegOpenKeyExW(HKEY_CURRENT_USER, run_key, 0, access, &key);
  if (result == ERROR_FILE_NOT_FOUND && request == LOGIN_ENABLE)
    result = RegCreateKeyExW(HKEY_CURRENT_USER, run_key, 0, NULL, 0, access, NULL, &key, NULL);
  if (result == ERROR_FILE_NOT_FOUND)
    return LOGIN_OFF;
  if (result != ERROR_SUCCESS)
    return LOGIN_ERROR;
  LoginState state = read_registration(key);
  if (request == LOGIN_ENABLE && state == LOGIN_OFF) {
    wchar_t command[261] = {L'"'};
    DWORD cap = sizeof command / sizeof *command - sizeof command_end / sizeof *command_end;
    DWORD n = GetModuleFileNameW(NULL, command + 1, cap);
    state = LOGIN_ERROR;
    if (n && n < cap) {
      wcscpy(command + n + 1, command_end);
      DWORD bytes = (n + 1) * sizeof *command + sizeof command_end;
      if (RegSetValueExW(key, value_name, 0, REG_SZ, (const BYTE *)command, bytes) == ERROR_SUCCESS)
        state = LOGIN_ON;
    }
  } else if (request == LOGIN_DISABLE && state == LOGIN_ON) {
    result = RegDeleteValueW(key, value_name);
    state = result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND ? LOGIN_OFF : LOGIN_ERROR;
  }
  RegCloseKey(key);
  return state;
}

LoginState login_registration(LoginRequest request) {
  if (request == LOGIN_STATUS)
    return registry_registration(request);
  HANDLE lock = CreateMutexW(NULL, FALSE, L"Local\\org.imtools.pstray.login");
  if (!lock)
    return LOGIN_ERROR;
  DWORD wait = WaitForSingleObject(lock, 2000);
  LoginState state = LOGIN_ERROR;
  if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
    state = registry_registration(request);
    ReleaseMutex(lock);
  }
  CloseHandle(lock);
  return state;
}

#else
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __APPLE__
#import <Foundation/Foundation.h>
#include <mach-o/dyld.h>
#else
#include <dbus/dbus.h>
#endif

static bool parent_directory(char *path) {
  for (char *p = path + 1;; p++) {
    if (*p && *p != '/')
      continue;
    char next = *p;
    *p = 0;
    bool made = !mkdir(path, 0700) || errno == EEXIST;
    *p = next;
    if (!made || !next)
      return made;
  }
}

enum { ENTRY_CAP = 4 * PATH_MAX + 256 };
static bool owned_entry(const char *entry);

static LoginState read_registration(int dir, const char *name, struct stat *seen) {
  if (fstatat(dir, name, seen, AT_SYMLINK_NOFOLLOW))
    return errno == ENOENT ? LOGIN_OFF : LOGIN_ERROR;
  if (!S_ISREG(seen->st_mode) || seen->st_uid != geteuid() || seen->st_size <= 0 || seen->st_size >= ENTRY_CAP)
    return LOGIN_CONFLICT;
  int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0)
    return LOGIN_ERROR;
  struct stat opened;
  char entry[ENTRY_CAP];
  size_t used = 0;
  LoginState state = LOGIN_ERROR;
  if (!fstat(fd, &opened) && opened.st_dev == seen->st_dev && opened.st_ino == seen->st_ino) {
    while (used < sizeof entry) {
      ssize_t n = read(fd, entry + used, sizeof entry - used);
      if (n < 0 && errno == EINTR)
        continue;
      if (n < 0)
        break;
      if (!n) {
        entry[used] = 0;
        state = !memchr(entry, 0, used) && owned_entry(entry) ? LOGIN_ON : LOGIN_CONFLICT;
        break;
      }
      used += (size_t)n;
    }
  }
  close(fd);
  return state;
}

static LoginState publish(int dir, const char *directory, const char *name, const char *contents) {
  char temp[PATH_MAX];
  int n = snprintf(temp, sizeof temp, "%s/.pstray.XXXXXX", directory);
  if (n < 0 || (size_t)n >= sizeof temp)
    return LOGIN_ERROR;
  int fd = mkstemp(temp);
  if (fd < 0)
    return LOGIN_ERROR;
  const char *basename = strrchr(temp, '/') + 1;
  FILE *file = fdopen(fd, "w");
  bool ready = false;
  if (file) {
    ready = fputs(contents, file) >= 0 && !fflush(file) && !fsync(fd);
    if (fclose(file))
      ready = false;
  } else
    close(fd);
  LoginState state = LOGIN_ERROR;
  if (ready)
    state = !linkat(dir, basename, dir, name, 0) ? LOGIN_ON : errno == EEXIST ? LOGIN_CONFLICT : LOGIN_ERROR;
  unlinkat(dir, basename, 0);
  return state;
}

static LoginState file_registration(char *directory, const char *name, const char *contents, LoginRequest request) {
  if (request == LOGIN_ENABLE && !parent_directory(directory))
    return LOGIN_ERROR;
  int dir = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dir < 0)
    return errno == ENOENT && request != LOGIN_ENABLE ? LOGIN_OFF : LOGIN_ERROR;
  LoginState state = LOGIN_ERROR;
  if (request == LOGIN_STATUS || !flock(dir, LOCK_EX | LOCK_NB)) {
    struct stat seen, current;
    state = read_registration(dir, name, &seen);
    if (request == LOGIN_ENABLE && state == LOGIN_OFF)
      state = contents ? publish(dir, directory, name, contents) : LOGIN_ERROR;
    else if (request == LOGIN_DISABLE && state == LOGIN_ON)
      state = !fstatat(dir, name, &current, AT_SYMLINK_NOFOLLOW) && current.st_dev == seen.st_dev &&
                      current.st_ino == seen.st_ino && !unlinkat(dir, name, 0)
                  ? LOGIN_OFF
                  : LOGIN_ERROR;
  }
  close(dir);
  return state;
}

#ifdef __APPLE__
static bool owned_entry(const char *entry) {
  NSData *data = [NSData dataWithBytes:entry length:strlen(entry)];
  id plist = [NSPropertyListSerialization propertyListWithData:data options:0 format:nil error:nil];
  if (![plist isKindOfClass:NSDictionary.class] || [plist count] != 4 || ![plist[@"Label"] isEqual:@LOGIN_ID] ||
      ![plist[@"LimitLoadToSessionType"] isEqual:@"Aqua"] || ![plist[@"RunAtLoad"] isEqual:@YES])
    return false;
  id args = plist[@"ProgramArguments"];
  return [args isKindOfClass:NSArray.class] && [args count] == 2 && [args[0] isKindOfClass:NSString.class] &&
         [args[0] hasPrefix:@"/"] && [args[1] isEqual:@"--pstray-login"];
}

static NSString *launch_agent(void) {
  char exe[PATH_MAX], absolute[PATH_MAX];
  uint32_t size = sizeof exe;
  if (_NSGetExecutablePath(exe, &size) || !realpath(exe, absolute) || access(absolute, X_OK))
    return nil;
  NSString *path = [NSString stringWithUTF8String:absolute];
  if (!path)
    return nil;
  NSDictionary *job = @{
    @"Label" : @LOGIN_ID,
    @"ProgramArguments" : @[ path, @"--pstray-login" ],
    @"LimitLoadToSessionType" : @"Aqua",
    @"RunAtLoad" : @YES
  };
  NSData *plist =
      [NSPropertyListSerialization dataWithPropertyList:job format:NSPropertyListXMLFormat_v1_0 options:0 error:nil];
  return [[NSString alloc] initWithData:plist encoding:NSUTF8StringEncoding];
}

LoginState login_registration(LoginRequest request) {
  @autoreleasepool {
    NSString *home = NSHomeDirectory();
    char directory[PATH_MAX];
    int n = snprintf(directory, sizeof directory, "%s/Library/LaunchAgents", home.fileSystemRepresentation);
    if (n < 0 || (size_t)n >= sizeof directory)
      return LOGIN_ERROR;
    NSString *xml = request == LOGIN_ENABLE ? launch_agent() : nil;
    return file_registration(directory, LOGIN_ID ".plist", xml.UTF8String, request);
  }
}
#else
static const char *config_home(void) {
  const char *home = getenv("HOME");
  if (home && home[0] == '/')
    return home;
  struct passwd *user = getpwuid(geteuid());
  return user && user->pw_dir[0] == '/' ? user->pw_dir : NULL;
}

static const char desktop_start[] =
    "[Desktop Entry]\nType=Application\nName=pstray\nIcon=" LOGIN_ID "\nExec=/usr/bin/env -- \"";
static const char desktop_end[] = "\" --pstray-login\n";

static bool owned_entry(const char *entry) {
  size_t prefix = sizeof desktop_start - 1, suffix = sizeof desktop_end - 1;
  size_t len = strlen(entry);
  if (len <= prefix + suffix || strncmp(entry, desktop_start, prefix) || entry[prefix] != '/' ||
      strcmp(entry + len - suffix, desktop_end))
    return false;
  const char *end = entry + len - suffix;
  for (const char *p = entry + prefix; p < end; p++) {
    if (*p == '"' || *p == '\n' || *p == '\r')
      return false;
    if (*p == '\\') {
      if (++p == end)
        return false;
      if (*p == '\\') {
        if (++p == end || !strchr("\\\"$`", *p))
          return false;
        if (*p == '\\' && (++p == end || *p != '\\'))
          return false;
      } else if (!strchr("nrt", *p))
        return false;
    }
  }
  return true;
}

static bool desktop_entry(char *out, const char *exe) {
  if (strchr(exe, '=') || !dbus_validate_utf8(exe, NULL))
    return false;
  out = stpcpy(out, desktop_start);
  for (; *exe; exe++) {
    if (*exe == '\\' || *exe == '"' || *exe == '`' || *exe == '$')
      out = stpcpy(out, "\\\\");
    if (*exe == '\\')
      *out++ = '\\';
    if (*exe == '%')
      *out++ = '%';
    const char *escape = *exe == '\n' ? "\\n" : *exe == '\r' ? "\\r" : *exe == '\t' ? "\\t" : NULL;
    if (escape)
      out = stpcpy(out, escape);
    else
      *out++ = *exe;
  }
  strcpy(out, desktop_end);
  return true;
}

LoginState login_registration(LoginRequest request) {
  char directory[PATH_MAX], contents[ENTRY_CAP];
  const char *xdg = getenv("XDG_CONFIG_HOME");
  bool custom = xdg && xdg[0] == '/';
  const char *base = custom ? xdg : config_home();
  if (!base)
    return LOGIN_ERROR;
  int n = snprintf(directory, sizeof directory, "%s%s/autostart", base, custom ? "" : "/.config");
  if (n < 0 || (size_t)n >= sizeof directory)
    return LOGIN_ERROR;
  const char *entry = NULL;
  if (request == LOGIN_ENABLE) {
    char exe[PATH_MAX];
    ssize_t size = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (size > 0 && (size_t)size < sizeof exe - 1) {
      exe[size] = 0;
      if (!access(exe, X_OK) && desktop_entry(contents, exe))
        entry = contents;
    }
  }
  return file_registration(directory, LOGIN_ID ".desktop", entry, request);
}
#endif
#endif
