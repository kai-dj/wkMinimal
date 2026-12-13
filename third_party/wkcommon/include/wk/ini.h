// wkCommon – path, file and INI helpers
#pragma once
#include <windows.h>
#include <string>
#include <utility>
#include <vector>

namespace wk {

// Directory containing this DLL (without trailing backslash).
std::string dllDir(HINSTANCE self);

bool fileExists(const std::string &path);
std::string trim(const std::string &s);

// Reads an INI section as (key, value) pairs, skipping blank/comment lines
// and stripping trailing " ; comment" suffixes while keeping bare ';' keys.
std::vector<std::pair<std::string, std::string>> readSection(const std::string &file,
                                                             const char *section);

}  // namespace wk
