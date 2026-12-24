#pragma once
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace home {
constexpr char live[] = "sdmc:/atmosphere/contents/0100000000001000";
constexpr char stage[] = "sdmc:/atmosphere/ps5launcher-stage";
constexpr char disabled[] = "sdmc:/atmosphere/ps5launcher-disabled";
constexpr char source[] = "romfs:/qlaunch";
constexpr const char* files[] = {"exefs.nsp", "toolbox.json", "ps5launcher.id"};

inline std::string path(const char* root, const char* file) {
    return std::string(root) + "/" + file;
}

inline bool absent(const char* dir) {
    struct stat s{};
    return stat(dir, &s) < 0 && errno == ENOENT;
}

inline bool same(const std::string& a, const std::string& b) {
    FILE* x = fopen(a.c_str(), "rb");
    if (!x) return false;
    FILE* y = fopen(b.c_str(), "rb");
    if (!y) { fclose(x); return false; }
    char l[8192], r[8192];
    bool ok = false;
    for (;;) {
        const size_t n = fread(l, 1, sizeof l, x);
        if (n != fread(r, 1, sizeof r, y) || memcmp(l, r, n)) { ok = false; break; }
        if (!n) break;
        ok = true;
    }
    ok = ok && feof(x) && feof(y) && !ferror(x) && !ferror(y);
    fclose(x);
    fclose(y);
    return ok;
}

inline bool ours(const char* root) {
    DIR* d = opendir(root);
    if (!d) return false;
    bool clean = true;
    errno = 0;
    while (auto* e = readdir(d)) {
        const char* n = e->d_name;
        if (!strcmp(n, ".") || !strcmp(n, "..")) continue;
        bool known = false;
        for (auto* file : files) if (!strcmp(n, file)) known = true;
        if (!known) { clean = false; break; }
    }
    // libnx fsdev uses ENOENT to report the end of a directory.
    if (errno && errno != ENOENT) clean = false;
    closedir(d);
    if (!clean) return false;
    for (auto* file : files)
        if (!same(path(source, file), path(root, file))) return false;
    return true;
}

inline bool copyOne(const char* file) {
    const auto src = path(source, file), dst = path(stage, file);
    FILE* in = fopen(src.c_str(), "rb");
    if (!in) return false;
    FILE* out = fopen(dst.c_str(), "wb");
    if (!out) { fclose(in); return false; }
    char buf[16384];
    bool ok = true;
    while (size_t n = fread(buf, 1, sizeof buf, in)) {
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fclose(out)) ok = false;
    return ok && same(src, dst);
}

inline bool change(bool enable, std::string& error) {
    if (!enable) {
        if (!absent(disabled) || !ours(live) || rename(live, disabled)) {
            error = "Remoção bloqueada. Confira o backup e a pasta do HOME no PC.";
            return false;
        }
        return true;
    }
    struct stat info{};
    if (stat("sdmc:/atmosphere", &info) || !S_ISDIR(info.st_mode)) {
        error = "Pasta atmosphere ausente no SD.";
        return false;
    }
    if ((mkdir("sdmc:/atmosphere/contents", 0777) && errno != EEXIST) ||
        !absent(live) || mkdir(stage, 0777)) {
        error = "Conflito no SD. Confira a pasta do HOME e ps5launcher-stage.";
        return false;
    }
    bool ok = true;
    for (auto* file : files) if (!copyOne(file)) { ok = false; break; }
    if (ok && ours(stage) && absent(live) && !rename(stage, live)) return true;
    for (auto* file : files) remove(path(stage, file).c_str());
    rmdir(stage);
    error = "Falha ao preparar o HOME. Confira o SD antes de reiniciar.";
    return false;
}
}
