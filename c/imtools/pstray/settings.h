#ifndef PSTRAY_SETTINGS_H
#define PSTRAY_SETTINGS_H
#include <stdbool.h>

bool pstray_make_dirs(const char *path);
// A null result indicates that the setting was saved.
const char *pstray_save_setting(const char *path, const char *key, const char *value);

#endif
