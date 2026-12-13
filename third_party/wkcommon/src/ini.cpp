// wkCommon – path, file and INI helpers
#include "wk/ini.h"

#include <cstring>

namespace wk {

std::string dllDir(HINSTANCE self) {
    char path[MAX_PATH] = "";
    GetModuleFileNameA(self, path, sizeof path);
    std::string p(path);
    size_t slash = p.find_last_of("\\/");
    return slash == std::string::npos ? "." : p.substr(0, slash);
}

bool fileExists(const std::string &path) {
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::vector<std::pair<std::string, std::string>> readSection(const std::string &file,
                                                             const char *section) {
    std::vector<std::pair<std::string, std::string>> out;
    std::vector<char> buf(32768);
    DWORD n = GetPrivateProfileSectionA(section, buf.data(), buf.size(), file.c_str());
    for (const char *p = buf.data(); p < buf.data() + n && *p; p += strlen(p) + 1) {
        std::string line = trim(p);
        if (line.empty() || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string value = line.substr(eq + 1);
        for (size_t i = 1; i < value.size(); i++) {
            if (value[i] == ';' && (value[i - 1] == ' ' || value[i - 1] == '\t')) {
                std::string before = trim(value.substr(0, i));
                if (!before.empty() && before.back() != ',') {
                    value = before;
                    break;
                }
            }
        }
        out.emplace_back(trim(line.substr(0, eq)), trim(value));
    }
    return out;
}

}  // namespace wk
