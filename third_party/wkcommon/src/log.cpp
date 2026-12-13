// wkCommon – simple file logging
#include "wk/log.h"

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <string>

namespace wk {

static FILE *g_logFile = nullptr;

bool logOpenPath(const char *path, const char *fallbackPath) {
    logClose();
    if (path && *path) g_logFile = fopen(path, "w");
    if (!g_logFile && fallbackPath && *fallbackPath) g_logFile = fopen(fallbackPath, "w");
    return g_logFile != nullptr;
}

bool logOpenInSubdir(const char *dir, const char *subdir, const char *filename,
                     const char *fallbackPath) {
    std::string sub = std::string(dir ? dir : ".") + "\\" + (subdir ? subdir : "");
    CreateDirectoryA(sub.c_str(), nullptr);
    std::string full = sub + "\\" + (filename ? filename : "module.log");
    return logOpenPath(full.c_str(), fallbackPath);
}

void logClose() {
    if (g_logFile) {
        fclose(g_logFile);
        g_logFile = nullptr;
    }
}

void logf(const char *fmt, ...) {
    if (!g_logFile) return;
    va_list ap;
    va_start(ap, fmt);
#ifdef __MINGW32__
    __mingw_vfprintf(g_logFile, fmt, ap);
#else
    vfprintf(g_logFile, fmt, ap);
#endif
    va_end(ap);
    fflush(g_logFile);   // keep the log intact even if the game crashes
}

}  // namespace wk
