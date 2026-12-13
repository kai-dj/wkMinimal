// wkCommon – simple file logging
#pragma once

namespace wk {

// Opens a log file at `path`, falling back to `fallbackPath` (if non-null) on failure.
bool logOpenPath(const char *path, const char *fallbackPath = nullptr);

// Opens `<dir>\<subdir>\<filename>` (creating `<dir>\<subdir>`), with optional fallback path.
bool logOpenInSubdir(const char *dir, const char *subdir, const char *filename,
                     const char *fallbackPath = nullptr);

void logClose();
#ifdef __MINGW32__
void logf(const char *fmt, ...) __attribute__((format(gnu_printf, 1, 2)));
#else
void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#endif

}  // namespace wk
