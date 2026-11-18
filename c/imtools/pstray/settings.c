#include "../common/settings_write.h"
#include "settings.h"

bool pstray_make_dirs(const char *path) { return imtools_make_dirs(path); }

const char *pstray_save_setting(const char *path, const char *key, const char *value) {
  return imtools_save_setting(path, key, value);
}
