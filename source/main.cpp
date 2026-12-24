// PS5Launcher - source/main.cpp
// Launcher homebrew para Nintendo Switch (1280x720 @ 60 FPS)
// libnx + SDL2 + SDL2_image + SDL2_ttf + SDL2_mixer + libcurl

#include <switch.h>
#include <malloc.h>
#include "cover_window.hpp"
#include "home_install.hpp"
#include "boot_trace.hpp"
#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>
#include <SDL_mixer.h>
#include <curl/curl.h>

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <unistd.h>

// ============================================================================
//  Constantes
// ============================================================================
static const int SCREEN_W = 1280;
static const int SCREEN_H = 720;
static const float PI_F = 3.14159265f;

#define BASE_DIR  "sdmc:/switch/ps5-launcher"
#define MEDIA_DIR BASE_DIR "/media"
#define CACHE_DIR BASE_DIR "/cache"

static const SDL_Color WHITE = {255, 255, 255, 255};
static const SDL_Color DARK  = {14, 16, 24, 255};

// ============================================================================
//  Utilidades
// ============================================================================
static SDL_Window*   gWindow = nullptr;
static SDL_Renderer* gRen = nullptr;
static float         gTime = 0.0f;
static int           gTheme = 0;  // 0 = PS5, 1 = PS4, 2 = Moderno
static int           gColor = 0;  // fundo PS4: azul, vermelho, roxo
static bool          gWebpOk = false;
static bool          gPsmOk = false;
static bool          gNifmOk = false;
static bool          gPdmOk = false;
static bool          gNsOk = false;
static bool          gAccOk = false;
static bool          gSetSysOk = false;
static bool          gLblOk = false;
static u32               gPlayTimeGen = 0;
static AppletType        gAppletType = AppletType_Application;
static bool              gBootAsQlaunch = false;
static bool              gBootFsMounted = false;
static bool              gBootFsOk = false;
static bool              gBootTimeOk = false;
static bool              gBootHidOk = false;
static bool              gBootAppletOk = false;
static bool              gBootWinOk = false;
static bool              gBootSmOk = false;
static bool              gIsQlaunch = false;
static bool gAllowHomeArtwork = true;
static bool              gQlaunchNeedForeground = false;
static bool              gGameInFront = false;
static AppletApplication gRunningApp = {};
static bool              gHasRunningApp = false;
static u64               gRunningAppId = 0;
static std::string       gRunningAppName;
static bool              gLaunchPrepared = false;
static bool              gSleepRequested = false;
static u64               gReturnArtId = 0;
static const float       LAUNCH_SECONDS = 3.5f;

enum PowerExitAction { PWR_NONE = 0, PWR_REBOOT_HEKATE, PWR_SHUTDOWN };
static PowerExitAction   gPowerExit = PWR_NONE;

static void bootLog(const char* stage, bool reset = false) {
    if (gBootAsQlaunch) startup::record(stage);
    if (!gBootFsMounted) return;
    const char* file = gBootAsQlaunch ? BASE_DIR "/home-106.log" : BASE_DIR "/nro-106.log";
    FILE* f = fopen(file, reset ? "wb" : "ab");
    if (!f) return;
    fprintf(f, "%s\n", stage);
    fclose(f);
}

// Safe to use before global C++ constructors: only POD, stdio and the SD device.
static Result traceResult(const char* name, Result rc) {
    char line[128];
    snprintf(line, sizeof(line), "%s = 0x%08X", name, (unsigned)rc);
    bootLog(line);
    return rc;
}

static void mountBootStorage() {
    if (!gBootFsOk) {
        Result rc = fsInitialize();
        if (R_FAILED(rc)) diagAbortWithResult(rc);
        gBootFsOk = true;
    }
    const int attempts = gBootAsQlaunch ? 12 : 1;
    for (int i = 0; i < attempts; ++i) {
        Result rc = fsdevMountSdmc();
        if (R_SUCCEEDED(rc)) {
            gBootFsMounted = true;
            mkdir("sdmc:/switch", 0777);
            mkdir(BASE_DIR, 0777);
            bootLog(gBootAsQlaunch ? "SystemApplet SD mounted" : "NRO 1.0.6", true);
            return;
        }
        traceResult("fsdevMountSdmc", rc);
        if (i+1 < attempts) svcSleepThread(150000000);
    }
}

static void qlaunchGainForeground() {
    if (!gIsQlaunch) return;
    Result rc = appletRequestToGetForeground();
    if (R_FAILED(rc)) traceResult("foreground", rc);
}

extern "C" {
    extern u32 __nx_applet_type;
    void __libnx_init_time(void);
    void __libnx_init_cwd(void);
    void __attribute__((weak)) __nx_win_init(void);
    void __attribute__((weak)) __nx_win_exit(void);
    void __attribute__((weak)) userAppInit(void);
    void __attribute__((weak)) userAppExit(void);

    void __appInit(void) {
        Result rc;
        // The only NSO built by this project is the HOME replacement.
        // Determine its role before the first proxy request, even without ProgramId.
        gBootAsQlaunch = envIsNso();
        if (gBootAsQlaunch) __nx_applet_type = AppletType_SystemApplet;

        rc = smInitialize();
        if (R_FAILED(rc))
            diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_SM));
        gBootSmOk = true;

        if (gBootAsQlaunch) {
            rc = fsInitialize();
            if (R_FAILED(rc)) diagAbortWithResult(rc);
            gBootFsOk = true;
            startup::record("PS5Launcher 1.0.6 / SystemApplet / sm and fs ready");
            startup::start();
            bootLog("Firmware query");
        }
        if (hosversionGet() == 0) {
            rc = setsysInitialize();
            if (R_SUCCEEDED(rc)) {
                SetSysFirmwareVersion fw;
                rc = setsysGetFirmwareVersion(&fw);
                if (R_SUCCEEDED(rc))
                    hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
                setsysExit();
            }
        }

        if (gBootAsQlaunch) {
            u64 pid = 0;
            Result info = svcGetInfo(&pid, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
            traceResult("GetInfo", info);
            if (R_SUCCEEDED(info) && pid != 0x0100000000001000ULL)
                bootLog("Unexpected program ID");
            bootLog("Opening SystemApplet proxy");
        }
        rc = traceResult("appletInitialize", appletInitialize());
        if (R_FAILED(rc)) diagAbortWithResult(rc);
        gBootAppletOk = true;
        if (gBootAsQlaunch) {
            bootLog("Configuring foreground");
            traceResult("displayHandling", appletSetHandlesRequestToDisplay(false));
            traceResult("foreground", appletRequestToGetForeground());
        }

        if (__nx_applet_type != static_cast<u32>(AppletType_None)) {
            rc = traceResult("hidInitialize", hidInitialize());
            if (R_FAILED(rc))
                diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_HID));
            gBootHidOk = true;
        }

        rc = traceResult("timeInitialize", timeInitialize());
        if (R_FAILED(rc))
            diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_Time));
        gBootTimeOk = true;
        __libnx_init_time();

        bootLog("Mounting SD after AM and time");
        mountBootStorage();
        __libnx_init_cwd();

        if (&__nx_win_init) {
            bootLog("Creating display layer");
            __nx_win_init();
            bootLog("Display layer created");
            gBootWinOk = true;
            if (gBootAsQlaunch) {
                traceResult("displayApproval", appletApproveToDisplay());
                traceResult("idlePolicy", appletLoadAndApplyIdlePolicySettings());
            }
        }
        if (&userAppInit)
            userAppInit();
    }

    void __appExit(void) {
        if (&userAppExit) userAppExit();
        if (gBootWinOk && &__nx_win_exit) {
            __nx_win_exit();
            gBootWinOk = false;
        }
        if (gBootFsMounted) {
            fsdevUnmountAll();
            gBootFsMounted = false;
        }
        startup::stop();
        if (gBootFsOk) {
            fsExit();
            gBootFsOk = false;
        }
        if (gBootTimeOk) {
            timeExit();
            gBootTimeOk = false;
        }
        if (gBootHidOk) {
            hidExit();
            gBootHidOk = false;
        }
        if (gBootAppletOk) {
            appletExit();
            gBootAppletOk = false;
        }
        if (gBootSmOk) {
            smExit();
            gBootSmOk = false;
        }
    }
}
static u32           gBatteryNext = 0;
static u32           gBatteryVal = 100;
static u32 cachedBatteryPct() {
    if (!gPsmOk) return 100;
    u32 now = SDL_GetTicks();
    if (gBatteryNext == 0 || now >= gBatteryNext) {
        u32 pct = gBatteryVal;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&pct))) gBatteryVal = pct;
        gBatteryNext = now + 5000;
    }
    return gBatteryVal;
}

static float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static float approachf(float cur, float target, float speed, float dt) {
    return cur + (target - cur) * (1.0f - std::exp(-speed * dt));
}
static SDL_Color rgba(int r, int g, int b, int a) {
    SDL_Color c = {(Uint8)r, (Uint8)g, (Uint8)b, (Uint8)a};
    return c;
}
static SDL_Color withAlpha(SDL_Color c, float a) {
    c.a = (Uint8)clampf(c.a * a, 0, 255);
    return c;
}
static std::string format(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return buf;
}
static bool fileExists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}
static std::string titleHex(u64 id) { return format("%016" PRIX64, id); }

static std::string detectImageExt(const void* data, size_t size) {
    const unsigned char* m = (const unsigned char*)data;
    if (size >= 3 && m[0] == 0xFF && m[1] == 0xD8 && m[2] == 0xFF) return ".jpg";
    if (size >= 8 && m[0] == 0x89 && m[1] == 'P' && m[2] == 'N' && m[3] == 'G' &&
        m[4] == 0x0D && m[5] == 0x0A && m[6] == 0x1A && m[7] == 0x0A) return ".png";
    if (gWebpOk && size >= 12 && std::memcmp(m, "RIFF", 4) == 0 && std::memcmp(m + 8, "WEBP", 4) == 0) return ".webp";
    return "";
}

static SDL_Surface* loadSurfaceFromMem(const void* data, size_t size) {
    if (!data || size == 0 || size > 0x7FFFFFFFU) return nullptr;
    SDL_RWops* rw = SDL_RWFromConstMem(data, (int)size);
    if (!rw) return nullptr;
    return IMG_Load_RW(rw, 1);
}

static std::string utf8Lower(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'A' && c <= 'Z') {
            out += (char)(c + 32);
        } else if (c == 0xC3 && i + 1 < s.size()) {
            unsigned char n = (unsigned char)s[i + 1];
            if (n >= 0x80 && n <= 0x9E && n != 0x97) {
                out += (char)0xC3;
                out += (char)(n + 0x20);
                i++;
                continue;
            }
            out += (char)c;
            out += (char)n;
            i++;
        } else {
            out += (char)c;
        }
    }
    return out;
}

static void appendUtf8(std::string& out, unsigned int cp) {
    if (cp <= 0x7F) {
        out += (char)cp;
    } else if (cp <= 0x7FF) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0x10FFFF) {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

static bool hexQuad(const char* p, unsigned int& out) {
    unsigned int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned int)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned int)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned int)(c - 'A' + 10);
        else return false;
    }
    out = v;
    return true;
}

static std::string findMediaFile(const std::string& dir, const char* stem) {
    const char* exts[4] = {".png", ".jpg", ".jpeg", ".webp"};
    for (const char* ext : exts) {
        std::string p = dir + "/" + stem + ext;
        if (fileExists(p)) return p;
    }
    return "";
}

static void removeMediaFiles(const std::string& dir, const char* stem) {
    const char* exts[4] = {".png", ".jpg", ".jpeg", ".webp"};
    for (const char* ext : exts) remove((dir + "/" + stem + ext).c_str());
}

// ============================================================================
//  Primitivas de desenho (cantos arredondados reais com anti-aliasing)
// ============================================================================
static void roundedPath(const SDL_FRect& r, float rad, std::vector<SDL_FPoint>& pts, std::vector<SDL_FPoint>& nrm) {
    rad = clampf(rad, 0.5f, std::min(r.w, r.h) * 0.5f);
    const int seg = rad > 30 ? 8 : (rad > 8 ? 5 : 3);
    const float cx[4] = {r.x + r.w - rad, r.x + rad, r.x + rad, r.x + r.w - rad};
    const float cy[4] = {r.y + r.h - rad, r.y + r.h - rad, r.y + rad, r.y + rad};
    pts.clear();
    nrm.clear();
    if (pts.capacity() < 40) { pts.reserve(40); nrm.reserve(40); }
    for (int c = 0; c < 4; c++) {
        for (int i = 0; i <= seg; i++) {
            float a = (c + (float)i / seg) * PI_F * 0.5f;
            float nx = std::cos(a), ny = std::sin(a);
            pts.push_back({cx[c] + nx * rad, cy[c] + ny * rad});
            nrm.push_back({nx, ny});
        }
    }
}

// Preenche um retangulo arredondado, opcionalmente texturizado (uv normalizado)
static void fillRounded(SDL_FRect r, float rad, SDL_Color col, SDL_Texture* tex = nullptr, SDL_FRect uv = {0, 0, 1, 1}) {
    if (r.w < 1 || r.h < 1 || col.a == 0) return;
    static std::vector<SDL_FPoint> pts, nrm;
    static std::vector<SDL_Vertex> v;
    static std::vector<int> idx;
    if (v.capacity() < 128) { v.reserve(128); idx.reserve(384); }
    roundedPath(r, rad, pts, nrm);
    int n = (int)pts.size();
    v.clear();
    idx.clear();
    const float invW = 1.0f / r.w, invH = 1.0f / r.h;
    auto vert = [&](float x, float y, Uint8 a) {
        SDL_Vertex s;
        s.position = {x, y};
        s.color = col;
        s.color.a = a;
        s.tex_coord = {uv.x + uv.w * clampf((x - r.x) * invW, 0, 1), uv.y + uv.h * clampf((y - r.y) * invH, 0, 1)};
        v.push_back(s);
    };
    vert(r.x + r.w * 0.5f, r.y + r.h * 0.5f, col.a);
    for (int i = 0; i < n; i++) vert(pts[i].x - nrm[i].x * 0.5f, pts[i].y - nrm[i].y * 0.5f, col.a);
    for (int i = 0; i < n; i++) vert(pts[i].x + nrm[i].x * 0.7f, pts[i].y + nrm[i].y * 0.7f, 0);
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        int a = 1 + i, b = 1 + j, c = 1 + n + i, d = 1 + n + j;
        int tri[9] = {0, a, b, a, c, d, a, d, b};
        idx.insert(idx.end(), tri, tri + 9);
    }
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(gRen, tex, v.data(), (int)v.size(), idx.data(), (int)idx.size());
}

// Contorno arredondado com espessura
static void strokeRounded(SDL_FRect r, float rad, float th, SDL_Color col) {
    if (col.a == 0) return;
    static std::vector<SDL_FPoint> pts, nrm;
    static std::vector<SDL_Vertex> v;
    static std::vector<int> idx;
    if (v.capacity() < 160) { v.reserve(160); idx.reserve(720); }
    roundedPath(r, rad, pts, nrm);
    int n = (int)pts.size();
    v.clear();
    idx.clear();
    const float off[4] = {-th - 0.6f, -th, 0.0f, 0.7f};
    const Uint8 alpha[4] = {0, col.a, col.a, 0};
    for (int ring = 0; ring < 4; ring++) {
        for (int i = 0; i < n; i++) {
            SDL_Vertex s;
            s.position = {pts[i].x + nrm[i].x * off[ring], pts[i].y + nrm[i].y * off[ring]};
            s.color = col;
            s.color.a = alpha[ring];
            s.tex_coord = {0, 0};
            v.push_back(s);
        }
    }
    for (int ring = 0; ring < 3; ring++) {
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            int a = ring * n + i, b = ring * n + j, c = a + n, d = b + n;
            int tri[6] = {a, c, d, a, d, b};
            idx.insert(idx.end(), tri, tri + 6);
        }
    }
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(gRen, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
}

static void fillCircle(float cx, float cy, float r, SDL_Color c, SDL_Texture* tex = nullptr, SDL_FRect uv = {0, 0, 1, 1}) {
    SDL_FRect rc = {cx - r, cy - r, r * 2, r * 2};
    fillRounded(rc, r, c, tex, uv);
}
static void strokeCircle(float cx, float cy, float r, float th, SDL_Color c) {
    SDL_FRect rc = {cx - r, cy - r, r * 2, r * 2};
    strokeRounded(rc, r, th, c);
}

static void glowBorder(SDL_FRect r, float rad, float alpha) {
    float pulse = 0.5f + 0.5f * std::sin(gTime * 3.2f);
    SDL_FRect g = {r.x - 7.0f, r.y - 7.0f, r.w + 14.0f, r.h + 14.0f};
    strokeRounded(g, rad + 7.0f, 3.0f, rgba(190, 215, 255, (int)((28 + 20 * pulse) * alpha)));
    SDL_FRect b = {r.x - 4, r.y - 4, r.w + 8, r.h + 8};
    strokeRounded(b, rad + 4, 2.5f, rgba(255, 255, 255, (int)((185 + 70 * pulse) * alpha)));
}

static void hLine(float x1, float x2, float y, float th, SDL_Color c) {
    if (c.a == 0 || x2 <= x1) return;
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(gRen, c.r, c.g, c.b, c.a);
    SDL_FRect rc = {x1, y - th * 0.5f, x2 - x1, th};
    SDL_RenderFillRectF(gRen, &rc);
}

static void line(float x1, float y1, float x2, float y2, float th, SDL_Color c) {
    if (std::fabs(y1 - y2) < 0.1f && th <= 2.5f) {
        hLine(std::min(x1, x2), std::max(x1, x2), y1, th, c);
        return;
    }
    float dx = x2 - x1, dy = y2 - y1;
    float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.01f) return;
    float nx = -dy / len * th * 0.5f, ny = dx / len * th * 0.5f;
    SDL_Vertex v[4] = {
        {{x1 + nx, y1 + ny}, c, {0, 0}}, {{x2 + nx, y2 + ny}, c, {0, 0}},
        {{x2 - nx, y2 - ny}, c, {0, 0}}, {{x1 - nx, y1 - ny}, c, {0, 0}}};
    int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(gRen, nullptr, v, 4, idx, 6);
    if (th > 3.2f) {
        fillCircle(x1, y1, th * 0.5f, c);
        fillCircle(x2, y2, th * 0.5f, c);
    }
}

// Degrade de 4 cantos: topo-esq, topo-dir, base-dir, base-esq
static void gradientQuad(float x, float y, float w, float h, SDL_Color tl, SDL_Color tr, SDL_Color br, SDL_Color bl) {
    SDL_Vertex v[4] = {{{x, y}, tl, {0, 0}}, {{x + w, y}, tr, {0, 0}}, {{x + w, y + h}, br, {0, 0}}, {{x, y + h}, bl, {0, 0}}};
    int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(gRen, nullptr, v, 4, idx, 6);
}

// ============================================================================
//  Fontes (fonte compartilhada do sistema) e cache de texto
// ============================================================================
static PlFontData gFontData;
static std::map<int, TTF_Font*> gFonts;
struct TextTex { SDL_Texture* tex; int w, h; u32 used; };
static std::unordered_map<std::string, TextTex> gTextCache;
static u32 gFrame = 0;

static std::string makeTextKey(const std::string& s, int size, bool bold) {
    std::string key;
    key.reserve(s.size() + 6);
    key.push_back((char)('0' + (size / 10) % 10));
    key.push_back((char)('0' + size % 10));
    if (size >= 100) key.push_back((char)('0' + (size / 100) % 10));
    key.push_back(bold ? 'b' : 'n');
    key.push_back('|');
    key.append(s);
    return key;
}

static TTF_Font* font(int size, bool bold) {
    int key = size * 2 + (bold ? 1 : 0);
    auto it = gFonts.find(key);
    if (it != gFonts.end()) return it->second;
    TTF_Font* f = TTF_OpenFontRW(SDL_RWFromConstMem(gFontData.address, (int)gFontData.size), 1, size);
    if (f && bold) TTF_SetFontStyle(f, TTF_STYLE_BOLD);
    gFonts[key] = f;
    return f;
}

static const TextTex* textTexture(const std::string& s, int size, bool bold) {
    if (s.empty()) return nullptr;
    std::string key = makeTextKey(s, size, bold);
    auto it = gTextCache.find(key);
    if (it != gTextCache.end()) {
        it->second.used = gFrame;
        return &it->second;
    }
    TTF_Font* f = font(size, bold);
    if (!f) return nullptr;
    SDL_Surface* sf = TTF_RenderUTF8_Blended(f, s.c_str(), WHITE);
    if (!sf) return nullptr;
    TextTex t = {SDL_CreateTextureFromSurface(gRen, sf), sf->w, sf->h, gFrame};
    SDL_FreeSurface(sf);
    if (!t.tex) return nullptr;
    if (gTextCache.size() > 360) {
        for (auto i = gTextCache.begin(); i != gTextCache.end();) {
            if (gFrame - i->second.used > 180) {
                SDL_DestroyTexture(i->second.tex);
                i = gTextCache.erase(i);
            } else ++i;
        }
    }
    return &(gTextCache[std::move(key)] = t);
}

static int textWidth(const std::string& s, int size, bool bold = false) {
    if (s.empty()) return 0;
    static std::unordered_map<std::string, int> cache;
    std::string k = makeTextKey(s, size, bold);
    auto it = cache.find(k);
    if (it != cache.end()) return it->second;
    int w = 0, h = 0;
    TTF_Font* f = font(size, bold);
    if (f) TTF_SizeUTF8(f, s.c_str(), &w, &h);
    if (cache.size() > 2500) cache.clear();
    cache[std::move(k)] = w;
    return w;
}

// align: 0 = esquerda, 1 = centro, 2 = direita. y = topo do texto.
static void drawText(const std::string& s, float x, float y, int size, SDL_Color c, int align = 0, bool bold = false, bool shadow = true) {
    const TextTex* t = textTexture(s, size, bold);
    if (!t || c.a == 0) return;
    if (align == 1) x -= t->w / 2.0f;
    else if (align == 2) x -= t->w;
    SDL_Rect d = {(int)std::lround(x), (int)std::lround(y), t->w, t->h};
    if (shadow) {
        SDL_Rect sd = {d.x + 1, d.y + 2, d.w, d.h};
        SDL_SetTextureColorMod(t->tex, 0, 0, 0);
        SDL_SetTextureAlphaMod(t->tex, (Uint8)(c.a * 0.45f));
        SDL_RenderCopy(gRen, t->tex, nullptr, &sd);
    }
    SDL_SetTextureColorMod(t->tex, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t->tex, c.a);
    SDL_RenderCopy(gRen, t->tex, nullptr, &d);
}

static std::string ellipsize(std::string s, int size, bool bold, int maxW) {
    if (textWidth(s, size, bold) <= maxW) return s;
    while (!s.empty()) {
        // remove um caractere UTF-8 inteiro
        while (!s.empty() && (((unsigned char)s.back()) & 0xC0) == 0x80) s.pop_back();
        if (!s.empty()) s.pop_back();
        if (textWidth(s + "...", size, bold) <= maxW) break;
    }
    return s + "...";
}

// ============================================================================
//  Audio: arquivos opcionais + sintetizador PCM interno
// ============================================================================
enum Sfx { SFX_MOVE, SFX_SELECT, SFX_BACK, SFX_TAB, SFX_COUNT };

struct Audio {
    bool ok = false;
    bool sfxOn = true;
    bool musicOn = true;
    int volumePct = 100;
    int musicVolPct = 100;
    int rate = 48000;
    int channels = 2;
    Mix_Chunk* chunk[SFX_COUNT] = {};
    std::vector<Sint16> pcm[SFX_COUNT];
    std::vector<Sint16> ambientPcm;
    Mix_Chunk* ambient = nullptr;
    Mix_Music* music = nullptr;

    struct Note {
        float freq, freqEnd, start, dur, amp, decay, attack, harm2, air;
        Note(float f, float st, float d, float a, float dec)
            : freq(f), freqEnd(f), start(st), dur(d), amp(a), decay(dec), attack(0.004f), harm2(0.24f), air(0.0f) {}
        Note(float f, float fe, float st, float d, float a, float dec, float att, float h2, float ar)
            : freq(f), freqEnd(fe), start(st), dur(d), amp(a), decay(dec), attack(att), harm2(h2), air(ar) {}
    };

    void synth(std::vector<Sint16>& out, float length, const std::vector<Note>& notes,
               float cutoffHz = 3600.0f, float delaySec = 0.055f, float delayGain = 0.22f, bool stereoSpread = false) {
        int frames = (int)(length * rate);
        std::vector<float> mixL(frames, 0.0f), mixR(frames, 0.0f);
        u32 rng = 0x5A17C3E1U;
        auto noise = [&]() -> float {
            rng = rng * 1664525U + 1013904223U;
            return ((float)((rng >> 9) & 0xFFFF) / 32768.0f) - 1.0f;
        };
        for (size_t ni = 0; ni < notes.size(); ni++) {
            const Note& n = notes[ni];
            int s0 = (int)(n.start * rate);
            int len = (int)(n.dur * rate);
            float phase = 0.0f;
            float lpAir = 0.0f;
            float pan = stereoSpread ? (ni % 2 == 0 ? 0.85f : 1.0f) : 1.0f;
            float panR = stereoSpread ? (ni % 2 == 0 ? 1.0f : 0.85f) : 1.0f;
            for (int i = 0; i < len && s0 + i < frames; i++) {
                float t = (float)i / rate;
                float u = clampf(t / std::max(0.001f, n.dur), 0.0f, 1.0f);
                float att = std::min(1.0f, t / std::max(0.001f, n.attack));
                att = att * att * (3.0f - 2.0f * att);
                float rel = std::min(1.0f, (n.dur - t) / std::min(0.04f, n.dur * 0.4f));
                float env = att * std::exp(-t * n.decay) * rel;
                float f = n.freq + (n.freqEnd - n.freq) * (1.0f - std::exp(-u * 5.0f));
                phase += 2.0f * PI_F * f / rate;
                float s = std::sin(phase)
                        + n.harm2 * std::sin(phase * 2.0f) * std::exp(-t * n.decay * 1.15f)
                        + n.harm2 * 0.30f * std::sin(phase * 3.0f) * std::exp(-t * n.decay * 2.0f);
                if (n.air > 0.0f) {
                    float a = clampf(2.0f * PI_F * 1800.0f / rate, 0.02f, 0.35f);
                    lpAir += (noise() - lpAir) * a;
                    s += lpAir * n.air * std::sin(u * PI_F);
                }
                float sample = s * env * n.amp;
                mixL[s0 + i] += sample * pan;
                mixR[s0 + i] += sample * panR;
            }
        }
        // filtro passa-baixa suave (remove brilho metalico / agudo estridente)
        float alpha = clampf(2.0f * PI_F * cutoffHz / rate, 0.02f, 0.95f);
        float lpL = 0.0f, lpR = 0.0f;
        for (int i = 0; i < frames; i++) {
            lpL += (mixL[i] - lpL) * alpha;
            lpR += (mixR[i] - lpR) * alpha;
            mixL[i] = lpL;
            mixR[i] = lpR;
        }
        // eco curto estereo suave
        int dL = (int)(delaySec * rate);
        int dR = (int)(delaySec * (stereoSpread ? 1.24f : 1.0f) * rate);
        if (delayGain > 0.0f) {
            for (int i = dL; i < frames; i++) mixL[i] += mixL[i - dL] * delayGain;
            for (int i = dR; i < frames; i++) mixR[i] += mixR[i - dR] * delayGain;
        }
        out.resize(frames * channels);
        for (int i = 0; i < frames; i++) {
            Sint16 vL = (Sint16)(clampf(mixL[i], -1, 1) * 32000);
            Sint16 vR = (Sint16)(clampf(mixR[i], -1, 1) * 32000);
            out[i * channels] = vL;
            if (channels > 1) out[i * channels + 1] = vR;
            for (int c = 2; c < channels; c++) out[i * channels + c] = vL;
        }
    }

    static const char* themeDir() {
        return gTheme == 1 ? "ps4/" : gTheme == 2 ? "modern/" : "ps5/";
    }

    // Pad ambiente distinto e fiel para cada tema em loop perfeito (16s)
    void synthAmbient() {
        const float len = 16.0f;
        int frames = (int)(len * rate);
        ambientPcm.resize(frames * channels);
        float lp[2] = {0.0f, 0.0f};
        float lpAlpha = clampf(2.0f * PI_F * 680.0f / rate, 0.01f, 0.5f);

        if (gTheme == 1) {
            // Tema 1 (PS4): pad ambiental profundo, calmo, ondas graves suaves (Cmaj7 grave)
            const float base[5] = {65.41f, 98.00f, 123.47f, 130.81f, 196.00f};
            float f[5];
            for (int k = 0; k < 5; k++) f[k] = std::round(base[k] * len) / len;
            lpAlpha = clampf(2.0f * PI_F * 480.0f / rate, 0.01f, 0.5f);
            for (int i = 0; i < frames; i++) {
                float t = (float)i / rate;
                float wave = 0.72f + 0.28f * std::sin(2 * PI_F * t * 2.0f / len);
                for (int c = 0; c < channels; c++) {
                    float s = 0.0f;
                    for (int k = 0; k < 5; k++) {
                        float lfo = 0.55f + 0.45f * std::sin(2 * PI_F * t * (k + 1) / len + k * 1.1f + c * 0.9f);
                        float w = 2 * PI_F * f[k] * t + (c == 1 ? 0.12f * k : 0.0f);
                        s += (std::sin(w) + 0.08f * std::sin(w * 2.0f)) * lfo * (0.056f - k * 0.008f);
                    }
                    s *= wave;
                    int ch = c < 2 ? c : 0;
                    lp[ch] += (s - lp[ch]) * lpAlpha;
                    ambientPcm[i * channels + c] = (Sint16)(clampf(lp[ch] * 2.2f, -1, 1) * 32000);
                }
            }
        } else if (gTheme == 2) {
            // Tema 2 (Moderno): atmosfera minimalista futurista limpa com pulso grave suave e notas espaciais
            const float base[4] = {73.42f, 110.00f, 146.83f, 220.00f};
            const float bell[4] = {440.00f, 554.37f, 659.25f, 880.00f};
            float f[4], fb[4];
            for (int k = 0; k < 4; k++) {
                f[k] = std::round(base[k] * len) / len;
                fb[k] = std::round(bell[k] * len) / len;
            }
            lpAlpha = clampf(2.0f * PI_F * 920.0f / rate, 0.01f, 0.5f);
            for (int i = 0; i < frames; i++) {
                float t = (float)i / rate;
                float pulse = 0.78f + 0.22f * std::sin(2 * PI_F * t * 4.0f / len);
                for (int c = 0; c < channels; c++) {
                    float s = 0.0f;
                    for (int k = 0; k < 4; k++) {
                        float w = 2 * PI_F * f[k] * t + (c == 1 ? 0.06f * k : 0.0f);
                        s += std::sin(w) * (k == 0 ? 0.055f * pulse : 0.028f);
                    }
                    // notas espaciais muito sutis em ciclos suaves
                    for (int k = 0; k < 4; k++) {
                        float phaseT = std::fmod(t + k * 4.0f, len);
                        if (phaseT < 3.5f) {
                            float env = std::sin(phaseT / 3.5f * PI_F);
                            env = env * env * 0.014f;
                            float pan = ((k + c) % 2 == 0) ? 1.0f : 0.6f;
                            s += std::sin(2 * PI_F * fb[k] * t) * env * pan;
                        }
                    }
                    int ch = c < 2 ? c : 0;
                    lp[ch] += (s - lp[ch]) * lpAlpha;
                    ambientPcm[i * channels + c] = (Sint16)(clampf(lp[ch] * 2.2f, -1, 1) * 32000);
                }
            }
        } else {
            // Tema 0 (PS5): pad etereo espacial quente e cristalino (Fmaj9 + brilho lento)
            const float base[5] = {87.31f, 130.81f, 164.81f, 196.00f, 246.94f};
            const float shim = std::round(523.25f * len) / len;
            float f[5];
            for (int k = 0; k < 5; k++) f[k] = std::round(base[k] * len) / len;
            lpAlpha = clampf(2.0f * PI_F * 760.0f / rate, 0.01f, 0.5f);
            for (int i = 0; i < frames; i++) {
                float t = (float)i / rate;
                float sLfo = 0.5f + 0.5f * std::sin(2 * PI_F * t * 1.0f / len);
                for (int c = 0; c < channels; c++) {
                    float s = 0.0f;
                    for (int k = 0; k < 5; k++) {
                        float lfo = 0.58f + 0.42f * std::sin(2 * PI_F * t * (k + 1) / len + k * 1.4f + c * 1.05f);
                        float w = 2 * PI_F * f[k] * t + (c == 1 ? 0.08f * k : 0.0f);
                        s += (std::sin(w) + 0.14f * std::sin(w * 2.0f)) * lfo * (0.048f - k * 0.006f);
                    }
                    s += std::sin(2 * PI_F * shim * t + c * 0.3f) * (0.008f + 0.010f * sLfo);
                    int ch = c < 2 ? c : 0;
                    lp[ch] += (s - lp[ch]) * lpAlpha;
                    ambientPcm[i * channels + c] = (Sint16)(clampf(lp[ch] * 2.2f, -1, 1) * 32000);
                }
            }
        }
    }

    static std::string findSfx(const char* name) {
        if (!gIsQlaunch) {
            std::string a = std::string("romfs:/sfx/") + name;
            if (fileExists(a)) return a;
        }
        std::string b = std::string(BASE_DIR "/sfx/") + name;
        if (fileExists(b)) return b;
        return "";
    }

    bool s16 = false;

    void loadSfx() {
        if (!ok) return;
        for (int c = 1; c < 8; c++) Mix_HaltChannel(c);
        for (int i = 0; i < SFX_COUNT; i++) {
            if (chunk[i]) Mix_FreeChunk(chunk[i]);
            chunk[i] = nullptr;
            pcm[i].clear();
        }
        const char* names[SFX_COUNT] = {"move.wav", "select.wav", "back.wav", "tab.wav"};
        const char* dir = themeDir();
        for (int i = 0; i < SFX_COUNT; i++) {
            std::string p = findSfx((std::string(dir) + names[i]).c_str());
            if (p.empty() && gTheme != 1) p = findSfx(names[i]);
            if (!p.empty()) chunk[i] = Mix_LoadWAV(p.c_str());
        }
        if (s16 && gTheme == 1) {
            if (!chunk[SFX_MOVE]) synth(pcm[SFX_MOVE], 0.08f, {{988, 0, 0.07f, 0.18f, 55}});
            if (!chunk[SFX_SELECT]) synth(pcm[SFX_SELECT], 0.35f, {{660, 0, 0.14f, 0.2f, 18}, {990, 0.08f, 0.24f, 0.18f, 14}});
            if (!chunk[SFX_BACK]) synth(pcm[SFX_BACK], 0.22f, {{494, 0, 0.1f, 0.2f, 24}, {330, 0.06f, 0.14f, 0.2f, 20}});
            if (!chunk[SFX_TAB]) synth(pcm[SFX_TAB], 0.2f, {{740, 0, 0.1f, 0.16f, 28}, {1110, 0.04f, 0.12f, 0.12f, 28}});
        } else if (s16 && gTheme == 2) {
            // Timbre Moderno: limpo, percussivo suave e minimalista
            if (!chunk[SFX_MOVE])
                synth(pcm[SFX_MOVE], 0.06f,
                      {Note(720.0f, 520.0f, 0.0f, 0.042f, 0.18f, 68.0f, 0.002f, 0.08f, 0.04f)},
                      2200.0f, 0.012f, 0.06f, false);
            if (!chunk[SFX_SELECT])
                synth(pcm[SFX_SELECT], 0.32f,
                      {Note(440.0f, 440.0f, 0.0f, 0.22f, 0.16f, 14.0f, 0.005f, 0.12f, 0.05f),
                       Note(659.25f, 659.25f, 0.016f, 0.24f, 0.13f, 14.0f, 0.006f, 0.08f, 0.0f)},
                      2600.0f, 0.040f, 0.16f, true);
            if (!chunk[SFX_BACK])
                synth(pcm[SFX_BACK], 0.16f,
                      {Note(392.0f, 261.63f, 0.0f, 0.12f, 0.20f, 28.0f, 0.004f, 0.08f, 0.03f)},
                      1400.0f, 0.022f, 0.08f, false);
            if (!chunk[SFX_TAB])
                synth(pcm[SFX_TAB], 0.18f,
                      {Note(587.33f, 783.99f, 0.0f, 0.12f, 0.14f, 22.0f, 0.008f, 0.08f, 0.12f)},
                      2400.0f, 0.030f, 0.12f, true);
        } else if (s16) {
            // Timbre PS5: macio, filtrado, sem beeps agudos
            if (!chunk[SFX_MOVE])
                synth(pcm[SFX_MOVE], 0.075f,
                      {Note(540.0f, 360.0f, 0.0f, 0.058f, 0.20f, 54.0f, 0.004f, 0.10f, 0.08f)},
                      1650.0f, 0.018f, 0.08f, false);
            if (!chunk[SFX_SELECT])
                synth(pcm[SFX_SELECT], 0.52f,
                      {Note(392.00f, 392.00f, 0.000f, 0.42f, 0.16f, 8.5f, 0.008f, 0.16f, 0.12f),
                       Note(587.33f, 587.33f, 0.018f, 0.40f, 0.13f, 9.5f, 0.010f, 0.12f, 0.0f),
                       Note(783.99f, 783.99f, 0.036f, 0.44f, 0.09f, 10.0f, 0.012f, 0.06f, 0.0f)},
                      2400.0f, 0.065f, 0.24f, true);
            if (!chunk[SFX_BACK])
                synth(pcm[SFX_BACK], 0.20f,
                      {Note(350.0f, 205.0f, 0.0f, 0.155f, 0.24f, 22.0f, 0.005f, 0.10f, 0.07f)},
                      1150.0f, 0.032f, 0.12f, false);
            if (!chunk[SFX_TAB])
                synth(pcm[SFX_TAB], 0.26f,
                      {Note(420.0f, 660.0f, 0.000f, 0.17f, 0.14f, 16.0f, 0.014f, 0.10f, 0.26f),
                       Note(840.0f, 990.0f, 0.025f, 0.19f, 0.07f, 18.0f, 0.016f, 0.04f, 0.0f)},
                      2100.0f, 0.048f, 0.18f, true);
        }
        if (s16) {
            for (int i = 0; i < SFX_COUNT; i++)
                if (!chunk[i] && !pcm[i].empty())
                    chunk[i] = Mix_QuickLoad_RAW((Uint8*)pcm[i].data(), (Uint32)(pcm[i].size() * sizeof(Sint16)));
        }
    }

    void loadBgm() {
        if (!ok) return;
        Mix_HaltMusic();
        Mix_HaltChannel(0);
        if (music) { Mix_FreeMusic(music); music = nullptr; }
        if (ambient) { Mix_FreeChunk(ambient); ambient = nullptr; }
        std::vector<Sint16>().swap(ambientPcm);
        if (!musicOn) {
            applyVolumes();
            return;
        }
        bootLog("Music assets");
        std::string bgm = findSfx((std::string(themeDir()) + "bgm.ogg").c_str());
        if (bgm.empty()) bgm = findSfx("bgm.ogg");
        if (!bgm.empty()) music = Mix_LoadMUS(bgm.c_str());
        if (!music && s16) {
            synthAmbient();
            ambient = Mix_QuickLoad_RAW((Uint8*)ambientPcm.data(), (Uint32)(ambientPcm.size() * sizeof(Sint16)));
        }
        applyVolumes();
        startLoadedMusic();
    }

    void init() {
        if (ok) return;
        bootLog("Mixer open");
        if (Mix_OpenAudio(48000, AUDIO_S16SYS, 2, 1024) != 0) {
            bootLog("Mixer unavailable");
            bootLog(Mix_GetError());
            return;
        }
        ok = true;
        Uint16 fmt = 0;
        if (!Mix_QuerySpec(&rate, &fmt, &channels) || rate <= 0 || rate > 192000 || channels < 1 || channels > 8) {
            ok = false;
            Mix_CloseAudio();
            bootLog("Invalid mixer format");
            return;
        }
        Mix_AllocateChannels(8);
        Mix_ReserveChannels(1);
        s16 = fmt == AUDIO_S16SYS;
        bootLog("Sound effects");
        loadSfx();
        bootLog(musicOn ? "Music requested" : "Music disabled");
        loadBgm();
        bootLog("Audio ready");
    }

    void applyVolumes() {
        if (!ok) return;
        int musVol = (MIX_MAX_VOLUME * volumePct * musicVolPct) / 10000;
        int ambVol = musVol;
        int sfxVol = (MIX_MAX_VOLUME * volumePct) / 100;
        Mix_VolumeMusic(musVol);
        Mix_Volume(0, ambVol);
        for (int ch = 1; ch < 8; ch++) Mix_Volume(ch, sfxVol);
    }

    void setVolumePct(int pct) {
        volumePct = std::max(0, std::min(100, pct));
        applyVolumes();
    }

    void setMusicVolPct(int pct) {
        musicVolPct = std::max(0, std::min(100, pct));
        applyVolumes();
    }

    void setMusic(bool on) {
        musicOn = on;
        if (!ok) return;
        if (!on) {
            Mix_HaltMusic();
            Mix_HaltChannel(0);
        } else if (!music && !ambient) {
            loadBgm();
        } else {
            startLoadedMusic();
        }
    }

    void startLoadedMusic() {
        if (!ok || !musicOn) return;
        if (music) {
            applyVolumes();
            Mix_FadeInMusic(music, -1, 1500);
        } else if (ambient) {
            applyVolumes();
            Mix_FadeInChannel(0, ambient, -1, 1500);
        }
    }

    void play(Sfx s) {
        if (ok && sfxOn && chunk[s]) {
            int ch = Mix_PlayChannel(-1, chunk[s], 0);
            if (ch >= 1) Mix_Volume(ch, (MIX_MAX_VOLUME * volumePct) / 100);
        }
    }

    void shutdown() {
        if (!ok) return;
        Mix_HaltChannel(-1);
        Mix_HaltMusic();
        for (int i = 0; i < SFX_COUNT; i++)
            if (chunk[i]) Mix_FreeChunk(chunk[i]);
        if (ambient) Mix_FreeChunk(ambient);
        if (music) Mix_FreeMusic(music);
        Mix_CloseAudio();
    }
};
static Audio gAudio;
static bool mixerInitialized = false;

// The system HOME must stay available even if an audio backend cannot open.
// This choice is session-only and never changes the user's saved preferences.
static bool enableLauncherAudio() {
    if (gAudio.ok) return true;
    bootLog("SDL audio init");
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        bootLog("Audio unavailable");
        bootLog(SDL_GetError());
        return false;
    }
    Mix_Init(MIX_INIT_OGG);
    mixerInitialized = true;
    gAudio.init();
    if (!gAudio.ok) {
        Mix_Quit();
        mixerInitialized = false;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    return gAudio.ok;
}

// ============================================================================
//  Dados: perfis e jogos
// ============================================================================
struct Profile {
    AccountUid uid;
    std::string name;
    SDL_Texture* avatar = nullptr;
};

enum Kind { K_GAME, K_BREW, K_ALBUM, K_MUSIC, K_FOLDER, K_LIBRARY };

struct Item {
    Kind kind = K_GAME;
    u64 id = 0;                    // Title ID, ou hash (0xFF...) para homebrew/sistema
    std::string key, path;         // chave salva no layout e caminho do .nro
    std::string name, original, publisher, version;
    int tab = 0;                   // 0 Jogos, 1 Midia, 2 Homebrews
    int order = 0;
    bool hidden = false;
    SDL_Texture* icon = nullptr;
    int iconW = 0, iconH = 0;
    bool coverChecked = false;
    unsigned coverFrame = 0;
    SDL_Texture* blur = nullptr;   // fundo de reserva gerado a partir do icone
};

static std::vector<Profile> gProfiles;
static std::vector<Item> gItems;
static std::vector<int> gView;     // itens visiveis na aba atual

static SDL_Texture* textureFromSurface(SDL_Surface* s) {
    if (!s) return nullptr;
    SDL_Texture* t = SDL_CreateTextureFromSurface(gRen, s);
    if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

static void loadProfiles() {
    for (auto& p : gProfiles)
        if (p.avatar) SDL_DestroyTexture(p.avatar);
    gProfiles.clear();

    AccountUid uids[ACC_USER_LIST_SIZE];
    s32 total = 0;
    if (gAccOk && R_SUCCEEDED(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &total))) {
        for (s32 i = 0; i < total; i++) {
            AccountProfile ap;
            if (R_FAILED(accountGetProfile(&ap, uids[i]))) continue;
            Profile p;
            p.uid = uids[i];
            p.name = "Jogador";
            AccountProfileBase base;
            std::memset(&base, 0, sizeof(base));
            if (R_SUCCEEDED(accountProfileGet(&ap, nullptr, &base)))
                p.name = std::string(base.nickname, strnlen(base.nickname, sizeof(base.nickname)));
            u32 size = 0, out = 0;
            if (R_SUCCEEDED(accountProfileGetImageSize(&ap, &size)) && size > 0) {
                std::vector<u8> buf(size);
                if (R_SUCCEEDED(accountProfileLoadImage(&ap, buf.data(), size, &out)) && out > 0) {
                    SDL_Surface* s = loadSurfaceFromMem(buf.data(), out);
                    p.avatar = textureFromSurface(s);
                    if (s) SDL_FreeSurface(s);
                }
            }
            accountProfileClose(&ap);
            gProfiles.push_back(p);
        }
    }
    if (gProfiles.empty()) {
        Profile p;
        std::memset(&p.uid, 0, sizeof(p.uid));
        p.name = "Convidado";
        gProfiles.push_back(p);
    }
}

// Nome e publicadora no idioma do sistema
static void readTitle(NacpStruct& nacp, std::string& name, std::string& author) {
    NacpLanguageEntry* e = nullptr;
    if (R_FAILED(nacpGetLanguageEntry(&nacp, &e)) || !e) return;
    name = std::string(e->name, strnlen(e->name, sizeof(e->name)));
    author = std::string(e->author, strnlen(e->author, sizeof(e->author)));
}

static SDL_Texture* makeBlur(SDL_Surface* src) {
    SDL_Surface* conv = SDL_ConvertSurfaceFormat(src, SDL_PIXELFORMAT_RGBA32, 0);
    if (!conv) return nullptr;
    SDL_Surface* small = SDL_CreateRGBSurfaceWithFormat(0, 16, 9, 32, SDL_PIXELFORMAT_RGBA32);
    SDL_Texture* t = nullptr;
    if (small) {
        SDL_SetSurfaceBlendMode(conv, SDL_BLENDMODE_NONE);
        SDL_Rect crop = {0, conv->h * 7 / 32, conv->w, conv->h * 9 / 16};
        SDL_SoftStretchLinear(conv, &crop, small, nullptr);
        t = textureFromSurface(small);
        SDL_FreeSurface(small);
    }
    SDL_FreeSurface(conv);
    return t;
}

// reduz a imagem para no maximo maxSide pixels (economia de memoria)
static SDL_Surface* shrink(SDL_Surface* s, int maxSide) {
    if (!s) return nullptr;
    SDL_Surface* conv = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(s);
    if (!conv || (conv->w <= maxSide && conv->h <= maxSide)) return conv;
    float k = (float)maxSide / std::max(conv->w, conv->h);
    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, std::max(1, (int)(conv->w * k)), std::max(1, (int)(conv->h * k)), 32, SDL_PIXELFORMAT_RGBA32);
    if (!out) {
        if (!gIsQlaunch) return conv;
        SDL_FreeSurface(conv);
        return nullptr;
    }
    SDL_SetSurfaceBlendMode(conv, SDL_BLENDMODE_NONE);
    SDL_SoftStretchLinear(conv, nullptr, out, nullptr);
    SDL_FreeSurface(conv);
    return out;
}

// Le icone e dados de um .nro
static SDL_Surface* readNro(const std::string& path, std::string* name, std::string* author, std::string* version, bool readIcon = true) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    SDL_Surface* icon = nullptr;
    NroHeader h;
    NroAssetHeader a;
    if (fseek(f, sizeof(NroStart), SEEK_SET) == 0 && fread(&h, sizeof(h), 1, f) == 1 && h.magic == NROHEADER_MAGIC &&
        fseek(f, h.size, SEEK_SET) == 0 && fread(&a, sizeof(a), 1, f) == 1 && a.magic == NROASSETHEADER_MAGIC) {
        if (readIcon && a.icon.size > 0 && a.icon.size < 2 * 1024 * 1024) {
            std::vector<u8> buf(a.icon.size);
            if (fseek(f, h.size + a.icon.offset, SEEK_SET) == 0 && fread(buf.data(), 1, buf.size(), f) == buf.size())
                icon = loadSurfaceFromMem(buf.data(), buf.size());
        }
        if (name && a.nacp.size >= sizeof(NacpStruct)) {
            NacpStruct* n = (NacpStruct*)std::malloc(sizeof(NacpStruct));
            if (n && fseek(f, h.size + a.nacp.offset, SEEK_SET) == 0 && fread(n, sizeof(NacpStruct), 1, f) == 1) {
                readTitle(*n, *name, *author);
                *version = std::string(n->display_version, strnlen(n->display_version, sizeof(n->display_version)));
            }
            std::free(n);
        }
    }
    fclose(f);
    return icon;
}

// Capa escolhida pelo usuario tem prioridade sobre o icone original
static void dropIcon(Item& it) {
    if (it.icon) SDL_DestroyTexture(it.icon);
    if (it.blur) SDL_DestroyTexture(it.blur);
    it.icon = it.blur = nullptr;
    it.iconW = it.iconH = 0;
}

static void loadIcon(Item& it, SDL_Surface* original = nullptr) {
    dropIcon(it);
    it.coverChecked = true;
    it.coverFrame = gFrame;
    SDL_Surface* icon = nullptr;
    std::string cover = findMediaFile(std::string(MEDIA_DIR "/") + titleHex(it.id), "cover");
    if (!cover.empty()) icon = IMG_Load(cover.c_str());
    if (icon) {
        if (original) SDL_FreeSurface(original);
    } else if (original) {
        icon = original;
    } else if (it.kind == K_BREW) {
        icon = readNro(it.path, nullptr, nullptr, nullptr);
    } else if (it.kind == K_GAME && gNsOk) {
        NsApplicationControlData* ctl = (NsApplicationControlData*)std::malloc(sizeof(NsApplicationControlData));
        u64 size = 0;
        if (ctl && R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, it.id, ctl, sizeof(*ctl), &size)) && size > sizeof(ctl->nacp))
            icon = loadSurfaceFromMem(ctl->icon, std::min((size_t)(size - sizeof(ctl->nacp)), sizeof(ctl->icon)));
        std::free(ctl);
    }
    icon = shrink(icon, 256);
    if (icon) {
        it.icon = textureFromSurface(icon);
        if (it.icon) SDL_QueryTexture(it.icon, nullptr, nullptr, &it.iconW, &it.iconH);
        it.blur = makeBlur(icon);
        SDL_FreeSurface(icon);
    }
}

static void loadGames(void (*progress)(int)) {
    if (!gNsOk) return;
    NsApplicationControlData* ctl = (NsApplicationControlData*)std::malloc(sizeof(NsApplicationControlData));
    if (!ctl) return;
    NsApplicationRecord records[32];
    s32 offset = 0, count = 0;
    while (R_SUCCEEDED(nsListApplicationRecord(records, 32, offset, &count)) && count > 0) {
        for (s32 i = 0; i < count; i++) {
            Item g;
            g.id = records[i].application_id;
            g.key = titleHex(g.id);
            u64 size = 0;
            std::memset(ctl, 0, sizeof(*ctl));
            SDL_Surface* icon = nullptr;
            if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, g.id, ctl, sizeof(*ctl), &size)) && size >= sizeof(ctl->nacp)) {
                readTitle(ctl->nacp, g.name, g.publisher);
                g.version = std::string(ctl->nacp.display_version, strnlen(ctl->nacp.display_version, sizeof(ctl->nacp.display_version)));
                size_t iconSize = std::min((size_t)(size - sizeof(ctl->nacp)), sizeof(ctl->icon));
                if (!gIsQlaunch && iconSize > 0) icon = loadSurfaceFromMem(ctl->icon, iconSize);
            }
            if (g.name.empty()) g.name = g.key;
            if (g.publisher.empty()) g.publisher = "Nintendo Switch";
            g.original = g.name;
            if (!gIsQlaunch) loadIcon(g, icon);
            gItems.push_back(g);
            if (progress) progress((int)gItems.size());
        }
        offset += count;
    }
    std::free(ctl);
}

static u64 hashPath(const std::string& p) {
    u64 h = 1469598103934665603ULL;
    for (unsigned char c : p) h = (h ^ c) * 1099511628211ULL;
    return h | 0xFF00000000000000ULL;
}

static void addBrew(const std::string& path, const std::string& self, void (*progress)(int)) {
    if (path.size() < 4 || strcasecmp(path.c_str() + path.size() - 4, ".nro") != 0) return;
    size_t slash = path.rfind('/');
    std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
    if ((!self.empty() && path == self) || strcasecmp(file.c_str(), "PS5Launcher.nro") == 0) return;
    Item b;
    b.kind = K_BREW;
    b.tab = 2;
    b.path = b.key = path;
    b.id = hashPath(path);
    SDL_Surface* icon = readNro(path, &b.name, &b.publisher, &b.version, !gIsQlaunch);
    if (b.name.empty()) b.name = file.substr(0, file.size() - 4);
    if (b.publisher.empty()) b.publisher = "Homebrew";
    b.original = b.name;
    if (!gIsQlaunch) loadIcon(b, icon);
    gItems.push_back(b);
    if (progress) progress((int)gItems.size());
}

static void loadHomebrews(const std::string& self, void (*progress)(int)) {
    const std::string root = "sdmc:/switch";
    DIR* d = opendir(root.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string p = root + "/" + e->d_name;
        struct stat st;
        if (stat(p.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            DIR* sub = opendir(p.c_str());
            if (!sub) continue;
            while (dirent* f = readdir(sub))
                if (f->d_name[0] != '.') addBrew(p + "/" + f->d_name, self, progress);
            closedir(sub);
        } else {
            addBrew(p, self, progress);
        }
    }
    closedir(d);
}

static void addSystem(Kind kind, const char* key, const char* name, u64 id) {
    Item it;
    it.kind = kind;
    it.tab = 1;
    it.key = key;
    it.id = id;
    it.name = it.original = name;
    it.publisher = "Nintendo Switch";
    if (!gIsQlaunch) loadIcon(it);
    gItems.push_back(it);
}

// layout.txt: chave <TAB> aba <TAB> oculto <TAB> ordem <TAB> nome
static void loadLayout() {
    FILE* f = fopen(BASE_DIR "/layout.txt", "r");
    if (!f) return;
    char line[1100];
    while (fgets(line, sizeof(line), f)) {
        std::vector<std::string> c(1);
        for (char* p = line; *p && *p != '\n' && *p != '\r'; p++) {
            if (*p == '\t') c.push_back("");
            else c.back() += *p;
        }
        if (c.size() < 4) continue;
        for (Item& it : gItems) {
            if (it.key != c[0]) continue;
            it.tab = std::max(0, std::min(2, atoi(c[1].c_str())));
            it.hidden = c[2] == "1";
            it.order = atoi(c[3].c_str());
            if (c.size() > 4 && !c[4].empty()) it.name = c[4];
        }
    }
    fclose(f);
}

static void saveLayout() {
    FILE* f = fopen(BASE_DIR "/layout.tmp", "w");
    if (!f) return;
    for (const Item& it : gItems)
        if (it.kind < K_FOLDER) fprintf(f, "%s\t%d\t%d\t%d\t%s\n", it.key.c_str(), it.tab, it.hidden ? 1 : 0, it.order, it.name == it.original ? "" : it.name.c_str());
    if (fclose(f) != 0) return;
    remove(BASE_DIR "/layout.txt");
    rename(BASE_DIR "/layout.tmp", BASE_DIR "/layout.txt");
}

static std::vector<std::string> gRecent;  // Title IDs, o mais recente primeiro
static void saveRecent() {
    FILE* f = fopen(BASE_DIR "/recent.txt", "w");
    if (!f) return;
    for (auto& k : gRecent) fprintf(f, "%s\n", k.c_str());
    fclose(f);
}
static void loadRecent() {
    FILE* f = fopen(BASE_DIR "/recent.txt", "r");
    if (!f) return;
    char b[64];
    while (fgets(b, sizeof(b), f)) {
        b[strcspn(b, "\r\n")] = 0;
        if (b[0]) gRecent.push_back(b);
    }
    fclose(f);
}
static void addRecent(const std::string& key) {
    gRecent.erase(std::remove(gRecent.begin(), gRecent.end(), key), gRecent.end());
    gRecent.insert(gRecent.begin(), key);
    if (gRecent.size() > 12) gRecent.resize(12);
    saveRecent();
}
static void saveConfig() {
    FILE* f = fopen(BASE_DIR "/config.txt", "w");
    if (!f) return;
    fprintf(f, "%d %d %d %d %d %d\n", gAudio.sfxOn ? 1 : 0, gAudio.musicOn ? 1 : 0, gTheme, gColor, gAudio.volumePct, gAudio.musicVolPct);
    fclose(f);
}
static void loadConfig() {
    FILE* f = fopen(BASE_DIR "/config.txt", "r");
    if (!f) return;
    int a = 1, b = 1, t = 0, c = 0, v = 100, mv = 100;
    int got = fscanf(f, "%d %d %d %d %d %d", &a, &b, &t, &c, &v, &mv);
    if (got >= 2) {
        gColor = c >= 0 && c < 3 ? c : 0;
        gAudio.sfxOn = a;
        gAudio.musicOn = b;
        gTheme = (t >= 0 && t <= 2) ? t : 0;
        if (got >= 5) gAudio.volumePct = std::max(0, std::min(100, v));
        if (got >= 6) gAudio.musicVolPct = std::max(0, std::min(100, mv));
    }
    fclose(f);
}

static void buildFull(int tab) {
    gView.clear();
    if (tab < 0) {
        for (auto& k : gRecent)
            for (size_t i = 0; i < gItems.size(); i++)
                if (gItems[i].key == k && gItems[i].kind == K_GAME && !gItems[i].hidden) gView.push_back((int)i);
        if (gTheme == 1) {
            if (gView.empty())
                for (size_t i = 0; i < gItems.size(); i++)
                    if (gItems[i].tab == 0 && !gItems[i].hidden) gView.push_back((int)i);
            for (size_t i = 0; i < gItems.size(); i++)
                if (gItems[i].kind == K_FOLDER) gView.push_back((int)i);
        } else if (gTheme == 2 && gView.empty()) {
            for (size_t i = 0; i < gItems.size(); i++)
                if (gItems[i].tab == 0 && !gItems[i].hidden) gView.push_back((int)i);
        }
        return;
    }
    for (size_t i = 0; i < gItems.size(); i++)
        if (gItems[i].tab == tab && !gItems[i].hidden) gView.push_back((int)i);
    std::stable_sort(gView.begin(), gView.end(), [](int a, int b) { return gItems[a].order < gItems[b].order; });
}

// recorte central (cover) para preencher um destino sem distorcer
static SDL_FRect coverUVDims(int w, int h, float dstW, float dstH) {
    SDL_FRect uv = {0, 0, 1, 1};
    if (w <= 0 || h <= 0 || dstW <= 0 || dstH <= 0) return uv;
    float src = (float)w / h, dst = dstW / dstH;
    if (src > dst) {
        uv.w = dst / src;
        uv.x = (1 - uv.w) * 0.5f;
    } else {
        uv.h = src / dst;
        uv.y = (1 - uv.h) * 0.5f;
    }
    return uv;
}
static SDL_FRect coverUV(SDL_Texture* t, float dstW, float dstH) {
    int w = 0, h = 0;
    if (!t || SDL_QueryTexture(t, nullptr, nullptr, &w, &h) != 0) return {0, 0, 1, 1};
    return coverUVDims(w, h, dstW, dstH);
}

// ============================================================================
//  Wallpapers: thread de trabalho (local -> cache -> download)
// ============================================================================
#include "image_worker.hpp"

struct Wallpapers {
    ImageWorker thread;
    SDL_mutex* mtx = nullptr;
    SDL_cond* cond = nullptr;
    SDL_atomic_t quit;
    bool netReady = false;

    // protegidos por mtx
    u64 wanted = 0;
    bool wantedForce = false;
    std::vector<std::pair<u64, SDL_Surface*>> done;

    // somente thread principal
    std::map<u64, SDL_Texture*> textures;
    std::map<SDL_Texture*, std::pair<int, int>> dims;
    std::vector<u64> order;
    std::map<u64, u32> failedAt;
    u64 pending = 0;

    static size_t writeCb(void* ptr, size_t s, size_t n, void* f) { return fwrite(ptr, s, n, (FILE*)f); }
    static int progressCb(void* self, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
        return SDL_AtomicGet(&((Wallpapers*)self)->quit);
    }

    bool download(u64 id, const std::string& dest) {
        if (!netReady || (id >> 56) == 0xFF) return false;  // homebrew nao tem arte online automatica
        std::string url = "https://tinfoil.media/ti/" + titleHex(id) + "/1280/720/";
        std::string tmp = dest + ".tmp";
        FILE* f = fopen(tmp.c_str(), "wb");
        if (!f) return false;
        CURL* c = curl_easy_init();
        if (!c) {
            fclose(f);
            remove(tmp.c_str());
            return false;
        }
        curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 12L);
        curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_USERAGENT, "PS5Launcher/1.0");
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progressCb);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, this);
        CURLcode res = curl_easy_perform(c);
        curl_easy_cleanup(c);
        fclose(f);

        // confere se realmente e uma imagem suportada pelo SDL_image (JPEG, PNG ou WebP se habilitado)
        bool valid = false;
        if (res == CURLE_OK) {
            FILE* r = fopen(tmp.c_str(), "rb");
            if (r) {
                unsigned char m[12] = {0};
                size_t got = fread(m, 1, sizeof(m), r);
                valid = !detectImageExt(m, got).empty();
                fclose(r);
            }
        }
        if (valid) {
            remove(dest.c_str());
            valid = rename(tmp.c_str(), dest.c_str()) == 0;
        }
        if (!valid) remove(tmp.c_str());
        return valid;
    }

    static SDL_Surface* loadScaled(const std::string& path) {
        SDL_Surface* s = IMG_Load(path.c_str());
        if (!s) return nullptr;
        SDL_Surface* conv = s;
        if (s->format->format != SDL_PIXELFORMAT_RGBA32) {
            conv = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGBA32, 0);
            SDL_FreeSurface(s);
        }
        if (!conv) return nullptr;
        // Recorta o centro em 16:9 (o que aparece na tela) e limita a 1280x720.
        SDL_Rect crop = {0, 0, conv->w, conv->h};
        if (conv->w * 9 > conv->h * 16) {
            crop.w = conv->h * 16 / 9;
            crop.x = (conv->w - crop.w) / 2;
        } else {
            crop.h = conv->w * 9 / 16;
            crop.y = (conv->h - crop.h) / 2;
        }
        const int outW = std::min(crop.w, SCREEN_W), outH = std::min(crop.h, SCREEN_H);
        if (outW == conv->w && outH == conv->h) return conv;
        SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, outW, outH, 32, SDL_PIXELFORMAT_RGBA32);
        if (!out) {
            if (!gIsQlaunch) return conv;
            SDL_FreeSurface(conv);
            return nullptr;
        }
        SDL_SetSurfaceBlendMode(conv, SDL_BLENDMODE_NONE);
        SDL_SoftStretchLinear(conv, &crop, out, nullptr);
        SDL_FreeSurface(conv);
        return out;
    }

    SDL_Surface* resolve(u64 id, bool force) {
        std::string hex = titleHex(id);
        std::string local = findMediaFile(std::string(MEDIA_DIR "/") + hex, "bg");
        if (!local.empty()) {
            SDL_Surface* s = loadScaled(local);
            if (s) return s;
        }
        std::string cache = std::string(CACHE_DIR "/") + hex + "_bg.jpg";
        if (!force && fileExists(cache)) {
            SDL_Surface* s = loadScaled(cache);
            if (s) return s;
            remove(cache.c_str());  // cache corrompido
        }
        if (download(id, cache)) {
            SDL_Surface* s = loadScaled(cache);
            if (s) return s;
            remove(cache.c_str());
        }
        return nullptr;
    }

    static int run(void* arg) {
        Wallpapers* w = (Wallpapers*)arg;
        if (!gIsQlaunch) svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1U << 1);
        while (true) {
            SDL_LockMutex(w->mtx);
            while (!w->wanted && !SDL_AtomicGet(&w->quit)) SDL_CondWait(w->cond, w->mtx);
            u64 id = w->wanted;
            bool force = w->wantedForce;
            w->wanted = 0;
            SDL_UnlockMutex(w->mtx);
            if (SDL_AtomicGet(&w->quit)) break;
            SDL_Surface* s = w->resolve(id, force);
            SDL_LockMutex(w->mtx);
            w->done.push_back(std::make_pair(id, s));
            SDL_UnlockMutex(w->mtx);
        }
        return 0;
    }

    void init(bool net) {
        netReady = net;
        SDL_AtomicSet(&quit, 0);
        mtx = SDL_CreateMutex();
        cond = SDL_CreateCond();
        if (!mtx || !cond) return;
        thread.start(gIsQlaunch, run, "wallpapers", 512 * 1024, this);
    }

    void request(u64 id, bool force = false) {
        if (!gAllowHomeArtwork || !thread) return;
        if (!force) {
            if (textures.count(id) || pending == id) return;
            auto it = failedAt.find(id);
            if (it != failedAt.end() && SDL_GetTicks() - it->second < 60000) return;
        }
        pending = id;
        SDL_LockMutex(mtx);
        wanted = id;
        wantedForce = force;
        SDL_CondSignal(cond);
        SDL_UnlockMutex(mtx);
    }

    // Converte no maximo 1 wallpaper por frame (evita engasgos ao passar jogos rapido)
    void poll(SDL_Texture*& cur, SDL_Texture*& prev) {
        if (!mtx) return;
        std::pair<u64, SDL_Surface*> r = {0, nullptr};
        bool has = false;
        SDL_LockMutex(mtx);
        if (!done.empty()) {
            r = done.back();
            done.pop_back();
            // descarta resultados antigos que ficaram para tras
            while (!done.empty()) {
                auto oldRes = done.back();
                done.pop_back();
                if (oldRes.second) SDL_FreeSurface(oldRes.second);
                if (pending == oldRes.first) pending = 0;
            }
            has = true;
        }
        SDL_UnlockMutex(mtx);
        if (!has) return;
        if (pending == r.first) pending = 0;
        if (!r.second) {
            failedAt[r.first] = SDL_GetTicks();
            return;
        }
        int sw = r.second->w, sh = r.second->h;
        SDL_Texture* t = textureFromSurface(r.second);
        SDL_FreeSurface(r.second);
        if (!t) return;
        auto old = textures.find(r.first);
        if (old != textures.end()) {
            if (cur == old->second) cur = nullptr;
            if (prev == old->second) prev = nullptr;
            dims.erase(old->second);
            SDL_DestroyTexture(old->second);
            order.erase(std::remove(order.begin(), order.end(), r.first), order.end());
        }
        textures[r.first] = t;
        dims[t] = {sw, sh};
        order.push_back(r.first);
        for (size_t i = 0; order.size() > (gIsQlaunch ? 3u : 6u) && i < order.size();) {
            SDL_Texture* v = textures[order[i]];
            if (v == cur || v == prev) {
                i++;
                continue;
            }
            dims.erase(v);
            SDL_DestroyTexture(v);
            textures.erase(order[i]);
            order.erase(order.begin() + i);
        }
    }

    void invalidate(u64 id, SDL_Texture*& cur, SDL_Texture*& prev) {
        failedAt.erase(id);
        if (pending == id) pending = 0;
        auto it = textures.find(id);
        if (it == textures.end()) return;
        if (cur == it->second) cur = nullptr;
        if (prev == it->second) prev = nullptr;
        dims.erase(it->second);
        SDL_DestroyTexture(it->second);
        textures.erase(it);
        order.erase(std::remove(order.begin(), order.end(), id), order.end());
    }

    void clearMemory(SDL_Texture*& cur, SDL_Texture*& prev) {
        for (auto& t : textures) {
            if (cur == t.second) cur = nullptr;
            if (prev == t.second) prev = nullptr;
            SDL_DestroyTexture(t.second);
        }
        textures.clear();
        dims.clear();
        order.clear();
        failedAt.clear();
        pending = 0;
    }

    bool getDims(SDL_Texture* t, int& w, int& h) const {
        auto it = dims.find(t);
        if (it == dims.end()) return false;
        w = it->second.first;
        h = it->second.second;
        return true;
    }

    SDL_Texture* get(u64 id) {
        auto it = textures.find(id);
        return it == textures.end() ? nullptr : it->second;
    }

    void shutdown() {
        if (thread) {
            SDL_LockMutex(mtx);
            SDL_AtomicSet(&quit, 1);
            SDL_CondSignal(cond);
            SDL_UnlockMutex(mtx);
            thread.join();
        }
        for (auto& r : done)
            if (r.second) SDL_FreeSurface(r.second);
        for (auto& t : textures) SDL_DestroyTexture(t.second);
        if (cond) SDL_DestroyCond(cond);
        if (mtx) SDL_DestroyMutex(mtx);
    }
};
static Wallpapers gWalls;

// ============================================================================
//  Efeitos de fundo (particulas, ondas, feixe de luz)
// ============================================================================
static SDL_Texture* gGlow = nullptr;

static void createGlow() {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, 128, 128, 32, SDL_PIXELFORMAT_RGBA32);
    if (!s) return;
    for (int y = 0; y < 128; y++) {
        Uint32* row = (Uint32*)((Uint8*)s->pixels + y * s->pitch);
        for (int x = 0; x < 128; x++) {
            float d = std::sqrt((x - 63.5f) * (x - 63.5f) + (y - 63.5f) * (y - 63.5f)) / 63.5f;
            float a = clampf(1.0f - d, 0, 1);
            row[x] = SDL_MapRGBA(s->format, 255, 255, 255, (Uint8)(a * a * 255));
        }
    }
    gGlow = SDL_CreateTextureFromSurface(gRen, s);
    SDL_FreeSurface(s);
    if (gGlow) SDL_SetTextureBlendMode(gGlow, SDL_BLENDMODE_ADD);
}

static void glow(float x, float y, float w, float h, SDL_Color c) {
    if (!gGlow) return;
    SDL_SetTextureColorMod(gGlow, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(gGlow, c.a);
    SDL_FRect d = {x - w / 2, y - h / 2, w, h};
    SDL_RenderCopyF(gRen, gGlow, nullptr, &d);
}

struct Particle { float x, y, speed, size, phase; };
static std::vector<Particle> gParticles;

static float rnd(float a, float b) { return a + (b - a) * (rand() / (float)RAND_MAX); }

static void initParticles() {
    gParticles.resize(22);
    for (auto& p : gParticles) p = {rnd(0, SCREEN_W), rnd(0, SCREEN_H), rnd(6, 24), rnd(3, 10), rnd(0, 6.28f)};
}

static void updateParticles(float dt) {
    for (auto& p : gParticles) {
        p.y -= p.speed * dt;
        p.x += std::sin(gTime * 0.6f + p.phase) * 8.0f * dt;
        if (p.y < -12) {
            p.y = SCREEN_H + 12;
            p.x = rnd(0, SCREEN_W);
        }
    }
}

static void drawParticles(float alpha) {
    if (gTheme == 1) return;
    SDL_Color pc = gTheme == 2 ? rgba(130, 240, 200, 255) : rgba(255, 205, 120, 255);
    float mul = gTheme == 2 ? 0.55f : 1.0f;
    for (const auto& p : gParticles) {
        float tw = 0.45f + 0.55f * std::sin(gTime * 1.4f + p.phase * 3);
        int a = (int)(clampf(40 + 150 * tw, 0, 255) * alpha * mul);
        glow(p.x, p.y, p.size, p.size, rgba(pc.r, pc.g, pc.b, a));
    }
}

static void drawRibbon(float baseY, float amp, float freq, float speed, float thick, SDL_Color col) {
    const int N = 40;
    static std::vector<SDL_Vertex> v;
    static std::vector<int> idx;
    v.clear();
    idx.clear();
    for (int i = 0; i <= N; i++) {
        float x = (float)SCREEN_W * i / N;
        float u = (float)i / N;
        float y = baseY + std::sin(u * freq + gTime * speed) * amp + std::sin(u * freq * 2.3f - gTime * speed * 0.7f) * amp * 0.35f;
        float th = thick * (0.55f + 0.45f * std::sin(u * 5.0f + gTime * speed * 1.3f));
        SDL_Color edge = col, mid = col;
        edge.a = 0;
        mid.a = (Uint8)(col.a * std::sin(u * PI_F));
        v.push_back({{x, y - th}, edge, {0, 0}});
        v.push_back({{x, y}, mid, {0, 0}});
        v.push_back({{x, y + th * 0.35f}, edge, {0, 0}});
        if (i < N) {
            int b = i * 3;
            int tri[12] = {b, b + 1, b + 4, b, b + 4, b + 3, b + 1, b + 2, b + 5, b + 1, b + 5, b + 4};
            idx.insert(idx.end(), tri, tri + 12);
        }
    }
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_ADD);
    SDL_RenderGeometry(gRen, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
}

static void drawAtmosphere() {
    if (gTheme == 1) {
        const SDL_Color top[3] = {{20, 92, 168, 255}, {160, 34, 48, 255}, {104, 48, 160, 255}};
        const SDL_Color bot[3] = {{4, 24, 70, 255}, {56, 6, 18, 255}, {30, 10, 60, 255}};
        gradientQuad(0, 0, SCREEN_W, SCREEN_H, top[gColor], top[gColor], bot[gColor], bot[gColor]);
        drawRibbon(430, 60, 4.0f, 0.5f, 110, rgba(255, 255, 255, 34));
        drawRibbon(480, 46, 5.5f, -0.35f, 70, rgba(255, 255, 255, 28));
        drawRibbon(540, 36, 3.5f, 0.25f, 130, rgba(255, 255, 255, 20));
        return;
    }
    if (gTheme == 2) {
        gradientQuad(0, 0, SCREEN_W, SCREEN_H, rgba(14, 24, 28, 255), rgba(8, 16, 22, 255), rgba(5, 9, 13, 255), rgba(8, 20, 18, 255));
        float breathe = 0.85f + 0.15f * std::sin(gTime * 0.7f);
        glow(240, 180, 760, 460, rgba(24, 185, 130, (int)(52 * breathe)));
        glow(1060, 560, 720, 440, rgba(20, 130, 175, (int)(44 * breathe)));
        return;
    }
    gradientQuad(0, 0, SCREEN_W, SCREEN_H, rgba(16, 16, 30, 255), rgba(8, 10, 22, 255), rgba(3, 4, 10, 255), rgba(6, 6, 14, 255));
    float breathe = 0.85f + 0.15f * std::sin(gTime * 0.8f);
    // feixe de luz dourada no canto superior esquerdo
    for (int i = 0; i < 3; i++) {
        float spread = 90.0f + i * 75.0f;
        SDL_Color c0 = rgba(255, 200, 110, (int)((34 - i * 8) * breathe));
        SDL_Color c1 = rgba(255, 190, 90, 0);
        SDL_Vertex v[3] = {{{-40, -40}, c0, {0, 0}},
                           {{820 + spread, 420 - spread}, c1, {0, 0}},
                           {{420 - spread, 560 + spread}, c1, {0, 0}}};
        SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_ADD);
        SDL_RenderGeometry(gRen, nullptr, v, 3, nullptr, 0);
    }
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
    glow(60, 20, 800, 560, rgba(255, 190, 100, (int)(85 * breathe)));
    glow(1100, 700, 900, 500, rgba(50, 80, 190, 70));
    drawRibbon(560, 45, 5.0f, 0.55f, 60, rgba(90, 130, 255, 60));
    drawRibbon(600, 34, 7.0f, -0.4f, 42, rgba(255, 190, 100, 55));
    drawRibbon(645, 28, 4.0f, 0.3f, 80, rgba(120, 90, 220, 45));
}

// ============================================================================
//  Icones vetoriais
// ============================================================================
static void iconSearch(float x, float y, SDL_Color c) {
    strokeCircle(x - 3, y - 3, 10, 2.6f, c);
    line(x + 4, y + 4, x + 11, y + 11, 3.2f, c);
}
static void iconGear(float x, float y, SDL_Color c) {
    for (int i = 0; i < 8; i++) {
        float a = i * PI_F / 4;
        line(x + std::cos(a) * 8, y + std::sin(a) * 8, x + std::cos(a) * 12, y + std::sin(a) * 12, 4.5f, c);
    }
    strokeCircle(x, y, 9.5f, 3.0f, c);
    strokeCircle(x, y, 4, 2.0f, c);
}
static void iconPower(float x, float y, SDL_Color c) {
    for (int i = 0; i < 24; i++) {
        float a0 = -PI_F / 2 + 0.6f + i * (2 * PI_F - 1.2f) / 24;
        float a1 = -PI_F / 2 + 0.6f + (i + 1) * (2 * PI_F - 1.2f) / 24;
        line(x + std::cos(a0) * 11, y + std::sin(a0) * 11, x + std::cos(a1) * 11, y + std::sin(a1) * 11, 2.6f, c);
    }
    line(x, y - 14, x, y - 3, 2.8f, c);
}
// console portatil: tela central com um controle de cada lado
static void iconPad(float x, float y, SDL_Color c) {
    SDL_Color d = rgba(20, 20, 32, c.a);
    fillRounded({x - 30, y - 13, 60, 26}, 8, c);
    fillRounded({x - 17, y - 10, 34, 20}, 2, d);
    fillRounded({x - 14, y - 7, 28, 14}, 1, withAlpha(c, 0.35f));
    fillCircle(x - 23.5f, y - 5, 3.2f, d);
    fillCircle(x + 23.5f, y + 4, 3.2f, d);
}
static void iconPlus(float x, float y, float s, SDL_Color c) {
    line(x - s, y, x + s, y, 4, c);
    line(x, y - s, x, y + s, 4, c);
}
// simbolo estilizado de um par de Joy-Cons (esquerdo vazado c/ analogico superior, direito preenchido c/ analogico inferior)
static void iconJoyConPair(float x, float y, SDL_Color fg, SDL_Color bg) {
    const float w = 18.0f, h = 42.0f, gap = 5.0f;
    float lx = x - gap * 0.5f - w;
    float rx = x + gap * 0.5f;
    float ty = y - h * 0.5f;
    // Joy-Con esquerdo: contorno vazado + analogico superior
    strokeRounded({lx, ty, w, h}, 7.0f, 3.2f, fg);
    fillCircle(lx + w * 0.5f, ty + 13.5f, 3.6f, fg);
    // Joy-Con direito: preenchido + analogico inferior
    fillRounded({rx, ty, w, h}, 7.0f, fg);
    fillCircle(rx + w * 0.5f, ty + h - 13.5f, 3.8f, bg);
}
static void iconLibraryGrid(float x, float y, SDL_Color c) {
    for (int i = 0; i < 4; i++)
        fillRounded({x - 8.5f + (i % 2) * 10.0f, y - 8.5f + (i / 2) * 10.0f, 7.0f, 7.0f}, 1.5f, c);
}
static void iconHomebrew(float x, float y, SDL_Color c) {
    // 3 cartuchos / livros estilizados estilo barra moderna
    strokeRounded({x - 10.5f, y - 9.0f, 5.2f, 18.0f}, 1.5f, 1.8f, c);
    strokeRounded({x - 2.6f, y - 9.0f, 5.2f, 18.0f}, 1.5f, 1.8f, c);
    line(x + 5.8f, y - 8.5f, x + 9.5f, y + 8.5f, 2.2f, c);
}
static void iconAlbumPic(float x, float y, SDL_Color c) {
    strokeRounded({x - 10.5f, y - 8.5f, 21.0f, 17.0f}, 2.5f, 2.0f, c);
    fillCircle(x - 4.5f, y - 3.0f, 2.0f, c);
    line(x - 7.5f, y + 5.5f, x - 1.0f, y - 0.5f, 2.0f, c);
    line(x - 1.0f, y - 0.5f, x + 7.5f, y + 5.5f, 2.0f, c);
}

static void drawAvatar(const Profile& p, float cx, float cy, float r, float alpha = 1.0f) {
    if (p.avatar) {
        fillCircle(cx, cy, r, rgba(255, 255, 255, (int)(255 * alpha)), p.avatar);
    } else {
        fillCircle(cx, cy, r, rgba(60, 70, 110, (int)(255 * alpha)));
        fillCircle(cx, cy - r * 0.2f, r * 0.28f, rgba(220, 225, 240, (int)(255 * alpha)));
        SDL_FRect b = {cx - r * 0.45f, cy + r * 0.18f, r * 0.9f, r * 0.45f};
        fillRounded(b, r * 0.22f, rgba(220, 225, 240, (int)(255 * alpha)));
    }
}

static std::string clockText() {
    static Uint32 nextMs = 0;
    static std::string cached = "--:--";
    Uint32 nowMs = SDL_GetTicks();
    if (nowMs >= nextMs) {
        time_t now = time(nullptr);
        struct tm* t = localtime(&now);
        cached = t ? format("%02d:%02d", t->tm_hour, t->tm_min) : "--:--";
        nextMs = nowMs + 1000;
    }
    return cached;
}

// ============================================================================
//  QR Code puro C++17 (ISO/IEC 18004 Model 2, versoes 1-6, Byte Mode, EC-L)
// ============================================================================
struct QrCode {
    int size = 0;
    std::vector<uint8_t> mod;

    bool at(int x, int y) const {
        return x >= 0 && y >= 0 && x < size && y < size && mod[y * size + x] != 0;
    }

    static uint8_t gfMul(uint8_t a, uint8_t b) {
        uint8_t r = 0;
        for (int i = 0; i < 8; i++) {
            if (b & 1) r ^= a;
            bool hi = (a & 0x80) != 0;
            a = (uint8_t)(a << 1);
            if (hi) a ^= 0x1D;
            b >>= 1;
        }
        return r;
    }

    static std::vector<uint8_t> rsEncode(const std::vector<uint8_t>& data, int ecLen) {
        std::vector<uint8_t> gen(ecLen + 1, 0);
        gen[0] = 1;
        uint8_t root = 1;
        for (int i = 0; i < ecLen; i++) {
            for (int j = i + 1; j > 0; j--) gen[j] = (uint8_t)(gen[j] ^ gfMul(gen[j - 1], root));
            root = gfMul(root, 2);
        }
        std::vector<uint8_t> rem(ecLen, 0);
        for (uint8_t b : data) {
            uint8_t f = (uint8_t)(b ^ rem[0]);
            for (int j = 0; j < ecLen - 1; j++) rem[j] = (uint8_t)(rem[j + 1] ^ gfMul(gen[j + 1], f));
            rem[ecLen - 1] = gfMul(gen[ecLen], f);
        }
        return rem;
    }

    static bool encode(const std::string& text, QrCode& out) {
        struct VerInfo { int dataBytes, ecBytes, blocks, align; };
        // EC Level L, versoes 1..6 (capacidade ate 134 bytes em Byte Mode)
        static const VerInfo tbl[6] = {
            {19, 7, 1, 0}, {34, 10, 1, 18}, {55, 15, 1, 22},
            {80, 20, 1, 26}, {108, 26, 1, 30}, {136, 18, 2, 34}
        };
        int ver = 0;
        for (int v = 1; v <= 6; v++) {
            if ((int)text.size() + 2 <= tbl[v - 1].dataBytes) { ver = v; break; }
        }
        if (ver == 0) return false;
        const VerInfo& vi = tbl[ver - 1];
        const int sz = 17 + ver * 4;

        // bitstream: mode 0100 (byte) + len (8 bits) + data + terminator + pad
        std::vector<uint8_t> bits;
        auto pushBits = [&](uint32_t v, int n) {
            for (int i = n - 1; i >= 0; i--) bits.push_back((uint8_t)((v >> i) & 1));
        };
        pushBits(0x4, 4);
        pushBits((uint32_t)text.size(), 8);
        for (unsigned char ch : text) pushBits(ch, 8);
        int capBits = vi.dataBytes * 8;
        for (int i = 0; i < 4 && (int)bits.size() < capBits; i++) bits.push_back(0);
        while (bits.size() % 8 != 0) bits.push_back(0);
        std::vector<uint8_t> data;
        for (size_t i = 0; i < bits.size(); i += 8) {
            uint8_t b = 0;
            for (int j = 0; j < 8; j++) b = (uint8_t)((b << 1) | bits[i + j]);
            data.push_back(b);
        }
        const uint8_t pads[2] = {0xEC, 0x11};
        for (int p = 0; (int)data.size() < vi.dataBytes; p++) data.push_back(pads[p & 1]);

        int blkData = vi.dataBytes / vi.blocks;
        std::vector<std::vector<uint8_t>> dBlocks(vi.blocks), eBlocks(vi.blocks);
        for (int b = 0; b < vi.blocks; b++) {
            dBlocks[b].assign(data.begin() + b * blkData, data.begin() + (b + 1) * blkData);
            eBlocks[b] = rsEncode(dBlocks[b], vi.ecBytes);
        }
        std::vector<uint8_t> cw;
        for (int i = 0; i < blkData; i++)
            for (int b = 0; b < vi.blocks; b++) cw.push_back(dBlocks[b][i]);
        for (int i = 0; i < vi.ecBytes; i++)
            for (int b = 0; b < vi.blocks; b++) cw.push_back(eBlocks[b][i]);

        std::vector<uint8_t> base(sz * sz, 0), isFunc(sz * sz, 0);
        auto setMod = [&](int x, int y, bool dark, bool fn) {
            if (x < 0 || y < 0 || x >= sz || y >= sz) return;
            base[y * sz + x] = dark ? 1 : 0;
            if (fn) isFunc[y * sz + x] = 1;
        };
        auto drawFinder = [&](int fx, int fy) {
            for (int dy = -1; dy <= 7; dy++) {
                for (int dx = -1; dx <= 7; dx++) {
                    int x = fx + dx, y = fy + dy;
                    if (x < 0 || y < 0 || x >= sz || y >= sz) continue;
                    bool dark = (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6) &&
                                (dx == 0 || dx == 6 || dy == 0 || dy == 6 ||
                                 (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4));
                    setMod(x, y, dark, true);
                }
            }
        };
        drawFinder(0, 0);
        drawFinder(sz - 7, 0);
        drawFinder(0, sz - 7);
        if (vi.align > 0) {
            int ac = vi.align;
            for (int dy = -2; dy <= 2; dy++) {
                for (int dx = -2; dx <= 2; dx++) {
                    int d = std::max(std::abs(dx), std::abs(dy));
                    setMod(ac + dx, ac + dy, d != 1, true);
                }
            }
        }
        for (int i = 8; i < sz - 8; i++) {
            setMod(i, 6, (i % 2) == 0, true);
            setMod(6, i, (i % 2) == 0, true);
        }
        setMod(8, sz - 8, true, true);
        // reserva areas de format info
        for (int i = 0; i <= 8; i++) {
            isFunc[8 * sz + i] = 1;
            isFunc[i * sz + 8] = 1;
        }
        for (int i = 0; i < 8; i++) {
            isFunc[8 * sz + (sz - 1 - i)] = 1;
            isFunc[(sz - 1 - i) * sz + 8] = 1;
        }

        // posiciona bits em zigue-zague
        size_t bitIdx = 0;
        const size_t totalBits = cw.size() * 8;
        bool up = true;
        for (int rx = sz - 1; rx >= 1; rx -= 2) {
            if (rx == 6) rx--;
            for (int step = 0; step < sz; step++) {
                int y = up ? (sz - 1 - step) : step;
                for (int dx = 0; dx < 2; dx++) {
                    int x = rx - dx;
                    if (isFunc[y * sz + x]) continue;
                    bool dark = false;
                    if (bitIdx < totalBits) {
                        dark = ((cw[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1) != 0;
                        bitIdx++;
                    }
                    base[y * sz + x] = dark ? 1 : 0;
                }
            }
            up = !up;
        }

        auto writeFmt = [&](std::vector<uint8_t>& grid, int mask) {
            uint32_t fmt = (uint32_t)((1 << 3) | mask); // EC level L = 01
            uint32_t rem = fmt << 10;
            for (int i = 14; i >= 10; i--)
                if ((rem >> i) & 1) rem ^= (0x537U << (i - 10));
            uint32_t bits15 = ((fmt << 10) | rem) ^ 0x5412U;
            for (int i = 0; i <= 5; i++) grid[8 * sz + i] = (uint8_t)((bits15 >> i) & 1);
            grid[8 * sz + 7] = (uint8_t)((bits15 >> 6) & 1);
            grid[8 * sz + 8] = (uint8_t)((bits15 >> 7) & 1);
            grid[7 * sz + 8] = (uint8_t)((bits15 >> 8) & 1);
            for (int i = 9; i < 15; i++) grid[(14 - i) * sz + 8] = (uint8_t)((bits15 >> i) & 1);
            for (int i = 0; i < 8; i++) grid[8 * sz + (sz - 1 - i)] = (uint8_t)((bits15 >> i) & 1);
            for (int i = 8; i < 15; i++) grid[(sz - 15 + i) * sz + 8] = (uint8_t)((bits15 >> i) & 1);
        };

        auto penalty = [&](const std::vector<uint8_t>& g) -> int {
            int score = 0;
            for (int y = 0; y < sz; y++) {
                int run = 1;
                for (int x = 1; x < sz; x++) {
                    if (g[y * sz + x] == g[y * sz + x - 1]) run++;
                    else { if (run >= 5) score += 3 + (run - 5); run = 1; }
                }
                if (run >= 5) score += 3 + (run - 5);
            }
            for (int x = 0; x < sz; x++) {
                int run = 1;
                for (int y = 1; y < sz; y++) {
                    if (g[y * sz + x] == g[(y - 1) * sz + x]) run++;
                    else { if (run >= 5) score += 3 + (run - 5); run = 1; }
                }
                if (run >= 5) score += 3 + (run - 5);
            }
            for (int y = 0; y < sz - 1; y++)
                for (int x = 0; x < sz - 1; x++) {
                    uint8_t c = g[y * sz + x];
                    if (c == g[y * sz + x + 1] && c == g[(y + 1) * sz + x] && c == g[(y + 1) * sz + x + 1])
                        score += 3;
                }
            return score;
        };

        int bestMask = 0, bestScore = 1 << 30;
        std::vector<uint8_t> bestGrid;
        for (int m = 0; m < 8; m++) {
            std::vector<uint8_t> g = base;
            for (int y = 0; y < sz; y++) {
                for (int x = 0; x < sz; x++) {
                    if (isFunc[y * sz + x]) continue;
                    bool inv = false;
                    switch (m) {
                        case 0: inv = ((y + x) % 2) == 0; break;
                        case 1: inv = (y % 2) == 0; break;
                        case 2: inv = (x % 3) == 0; break;
                        case 3: inv = ((y + x) % 3) == 0; break;
                        case 4: inv = (((y / 2) + (x / 3)) % 2) == 0; break;
                        case 5: inv = ((y * x) % 2 + (y * x) % 3) == 0; break;
                        case 6: inv = ((((y * x) % 2) + ((y * x) % 3)) % 2) == 0; break;
                        default: inv = ((((y + x) % 2) + ((y * x) % 3)) % 2) == 0; break;
                    }
                    if (inv) g[y * sz + x] ^= 1;
                }
            }
            writeFmt(g, m);
            int sc = penalty(g);
            if (sc < bestScore) { bestScore = sc; bestMask = m; bestGrid.swap(g); }
        }
        (void)bestMask;
        out.size = sz;
        out.mod.swap(bestGrid);
        return true;
    }
};

static void drawQr(const QrCode& qr, float x, float y, float boxSize) {
    fillRounded({x, y, boxSize, boxSize}, 12, WHITE);
    if (qr.size <= 0) return;
    const int quiet = 4;  // margem padrao ISO para leitura rapida no celular
    int total = qr.size + quiet * 2;
    float cell = boxSize / (float)total;
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(gRen, 14, 16, 24, 255);
    for (int my = 0; my < qr.size; my++) {
        for (int mx = 0; mx < qr.size; mx++) {
            if (!qr.at(mx, my)) continue;
            SDL_FRect rc = {
                x + (mx + quiet) * cell,
                y + (my + quiet) * cell,
                std::ceil(cell),
                std::ceil(cell)
            };
            SDL_RenderFillRectF(gRen, &rc);
        }
    }
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
}

static void iconDiscord(float x, float y, SDL_Color c) {
    fillRounded({x - 13, y - 9, 26, 17}, 6, c);
    SDL_Color hole = rgba(18, 20, 32, c.a);
    fillCircle(x - 5.2f, y - 0.5f, 2.7f, hole);
    fillCircle(x + 5.2f, y - 0.5f, 2.7f, hole);
    line(x - 8.5f, y - 8.5f, x - 4.5f, y - 10.5f, 2.2f, c);
    line(x + 8.5f, y - 8.5f, x + 4.5f, y - 10.5f, 2.2f, c);
}

static void iconSpeaker(float x, float y, SDL_Color c, bool muted = false) {
    fillRounded({x - 10, y - 4, 6, 8}, 1.2f, c);
    SDL_Vertex v[3] = {{{x - 5, y - 4}, c, {0, 0}}, {{x + 2, y - 9}, c, {0, 0}}, {{x + 2, y + 9}, c, {0, 0}}};
    SDL_RenderGeometry(gRen, nullptr, v, 3, nullptr, 0);
    if (muted) {
        line(x + 5, y - 4, x + 11, y + 4, 2.0f, c);
        line(x + 11, y - 4, x + 5, y + 4, 2.0f, c);
    } else {
        line(x + 6, y - 4, x + 6, y + 4, 2.0f, c);
        line(x + 10, y - 6.5f, x + 10, y + 6.5f, 2.0f, c);
    }
}

static void iconMusicNote(float x, float y, SDL_Color c) {
    fillCircle(x - 4, y + 6, 3.8f, c);
    line(x - 0.5f, y + 5, x - 0.5f, y - 8, 2.2f, c);
    line(x - 0.5f, y - 8, x + 8, y - 5, 3.0f, c);
}

static void iconCube(float x, float y, SDL_Color c) {
    float r = 10.0f;
    line(x, y - r, x + r * 0.88f, y - r * 0.48f, 2.0f, c);
    line(x + r * 0.88f, y - r * 0.48f, x + r * 0.88f, y + r * 0.48f, 2.0f, c);
    line(x + r * 0.88f, y + r * 0.48f, x, y + r, 2.0f, c);
    line(x, y + r, x - r * 0.88f, y + r * 0.48f, 2.0f, c);
    line(x - r * 0.88f, y + r * 0.48f, x - r * 0.88f, y - r * 0.48f, 2.0f, c);
    line(x - r * 0.88f, y - r * 0.48f, x, y - r, 2.0f, c);
    line(x, y, x, y + r, 2.0f, c);
    line(x, y, x + r * 0.88f, y - r * 0.48f, 2.0f, c);
    line(x, y, x - r * 0.88f, y - r * 0.48f, 2.0f, c);
}

static void iconStorage(float x, float y, SDL_Color c) {
    fillRounded({x - 10, y - 8, 20, 6.5f}, 3.0f, c);
    fillRounded({x - 10, y - 0.5f, 20, 8.5f}, 2.5f, withAlpha(c, 0.72f));
}

static void iconUserBadge(float x, float y, SDL_Color c) {
    fillRounded({x - 10, y - 10, 20, 20}, 4.0f, c);
    SDL_Color d = rgba(18, 20, 32, c.a);
    fillCircle(x - 3.8f, y - 2.2f, 1.9f, d);
    fillCircle(x + 3.8f, y - 2.2f, 1.9f, d);
    line(x - 4.0f, y + 4.0f, x + 4.0f, y + 4.0f, 2.0f, d);
}

static void iconSun(float x, float y, SDL_Color c) {
    fillCircle(x, y, 5.2f, c);
    for (int i = 0; i < 8; i++) {
        float a = i * PI_F / 4;
        line(x + std::cos(a) * 8.0f, y + std::sin(a) * 8.0f, x + std::cos(a) * 11.0f, y + std::sin(a) * 11.0f, 2.0f, c);
    }
}

static void iconWifi(float x, float y, SDL_Color c) {
    for (int k = 0; k < 4; k++)
        fillRounded({x - 10 + k * 6.0f, y + 5 - k * 4.5f, 3.8f, 4 + k * 4.5f}, 1.0f, c);
}

static void iconKey(float x, float y, SDL_Color c) {
    strokeCircle(x - 5, y, 5.5f, 2.1f, c);
    line(x + 0.5f, y, x + 11, y, 2.1f, c);
    line(x + 7, y, x + 7, y + 4.5f, 2.1f, c);
    line(x + 10.5f, y, x + 10.5f, y + 3.5f, 2.1f, c);
}

static void iconBook(float x, float y, SDL_Color c) {
    strokeRounded({x - 11, y - 8, 11, 16}, 2.0f, 2.0f, c);
    strokeRounded({x, y - 8, 11, 16}, 2.0f, 2.0f, c);
}

static void iconSmallPad(float x, float y, SDL_Color c) {
    fillRounded({x - 12, y - 6, 24, 12}, 5.0f, c);
    SDL_Color d = rgba(18, 20, 32, c.a);
    fillCircle(x - 6, y, 2.0f, d);
    fillCircle(x + 6, y, 2.0f, d);
}

static void iconBluetooth(float x, float y, SDL_Color c) {
    line(x, y - 10, x, y + 10, 2.0f, c);
    line(x, y - 10, x + 7, y - 4, 2.0f, c);
    line(x + 7, y - 4, x - 6, y + 5, 2.0f, c);
    line(x, y + 10, x + 7, y + 4, 2.0f, c);
    line(x + 7, y + 4, x - 6, y - 5, 2.0f, c);
}

static void iconTrash(float x, float y, SDL_Color c) {
    line(x - 8, y - 6, x + 8, y - 6, 2.0f, c);
    line(x - 3, y - 9, x + 3, y - 9, 2.0f, c);
    strokeRounded({x - 6.5f, y - 5, 13, 14}, 2.0f, 1.9f, c);
    line(x - 2, y - 2, x - 2, y + 6, 1.5f, c);
    line(x + 2, y - 2, x + 2, y + 6, 1.5f, c);
}

// ============================================================================
//  SteamGridDB: rede e JSON
// ============================================================================
struct JVal {
    std::string str;
    std::vector<std::pair<std::string, JVal>> obj;
    std::vector<JVal> arr;
    const JVal* get(const char* k) const {
        for (auto& p : obj)
            if (p.first == k) return &p.second;
        return nullptr;
    }
};

static void jsonSpace(const char*& p) {
    while (*p && strchr(" \t\r\n,:", *p)) p++;
}
static std::string jsonString(const char*& p) {
    std::string o;
    for (p++; *p && *p != '"'; p++) {
        if (*p != '\\') { o += *p; continue; }
        if (!*++p) break;
        if (*p == 'u') {
            unsigned int cp = 0;
            if (hexQuad(p + 1, cp)) {
                p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && p[1] == '\\' && p[2] == 'u') {
                    unsigned int lo = 0;
                    if (hexQuad(p + 3, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                        p += 6;
                    }
                }
                appendUtf8(o, cp);
            } else {
                o += '?';
            }
        } else if (*p == 'n') o += '\n';
        else if (*p == 'r') o += '\r';
        else if (*p == 't') o += '\t';
        else if (*p == 'b') o += '\b';
        else if (*p == 'f') o += '\f';
        else o += *p;
    }
    if (*p == '"') p++;
    return o;
}
static JVal jsonParse(const char*& p, int depth = 0) {
    JVal v;
    jsonSpace(p);
    if (depth > 16) { p += strlen(p); return v; }
    if (!*p) return v;
    if (*p == '{') {
        for (p++;;) {
            jsonSpace(p);
            if (*p != '"') break;
            std::string k = jsonString(p);
            v.obj.push_back(std::make_pair(k, jsonParse(p, depth + 1)));
        }
        if (*p == '}') p++;
    } else if (*p == '[') {
        for (p++;;) {
            jsonSpace(p);
            if (!*p || *p == ']' || *p == '}') break;
            const char* start = p;
            v.arr.push_back(jsonParse(p, depth + 1));
            if (p == start) break;
        }
        if (*p == ']') p++;
    } else if (*p == '"') {
        v.str = jsonString(p);
    } else {
        while (*p && !strchr(",]} \t\r\n", *p)) v.str += *p++;
    }
    return v;
}

static size_t memWrite(void* d, size_t s, size_t n, void* out) {
    std::string* o = (std::string*)out;
    constexpr size_t limit = 16 * 1024 * 1024;
    if (!s || o->size() > limit || n > (limit - o->size()) / s) return 0;
    o->append((char*)d, s * n);
    return s * n;
}
static int cancelCb(void* c, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return SDL_AtomicGet((SDL_atomic_t*)c);
}
static long httpGet(const std::string& url, const std::string& key, std::string& out, SDL_atomic_t* cancel) {
    out.clear();
    CURL* c = curl_easy_init();
    if (!c) return 0;
    curl_slist* h = nullptr;
    if (!key.empty()) h = curl_slist_append(h, ("Authorization: Bearer " + key).c_str());
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, memWrite);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 25L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "PS5Launcher/2.0");
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, cancelCb);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, cancel);
    long code = 0;
    if (curl_easy_perform(c) == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    curl_slist_free_all(h);
    return code;
}

static std::string urlEncode(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.') o += (char)c;
        else o += format("%%%02X", c);
    }
    return o;
}

static std::string sgdbKey() {
    char buf[128] = {0};
    FILE* f = fopen(BASE_DIR "/sgdb_key.txt", "r");
    if (!f) return "";
    if (!fgets(buf, sizeof(buf), f)) buf[0] = 0;
    fclose(f);
    std::string k;
    for (char* p = buf; *p; p++)
        if (isalnum((unsigned char)*p)) k += *p;
    return k;
}

struct ArtChoice {
    std::string source;              // URL (SteamGridDB) ou arquivo local
    SDL_Surface* surf = nullptr;     // miniatura vinda da thread
    SDL_Texture* tex = nullptr;
};

// Uma tarefa de rede por vez, fora da thread da interface
struct Job {
    SDL_Thread* thread = nullptr;
    SDL_atomic_t done, cancel;
    bool apply = false, hero = false, logo = false;
    std::string key, term, source, dest, ext, error;
    std::vector<ArtChoice> results;
    std::string gameId;                                        // vazio = buscar pelo nome
    int page = 0;
    std::vector<std::pair<std::string, std::string>> games;    // id, nome
    bool noImage = false;

    void search() {
        const std::string api = "https://www.steamgriddb.com/api/v2";
        std::string body;
        long code = 0;
        if (gameId.empty()) {
            code = httpGet(api + "/search/autocomplete/" + urlEncode(term), key, body, &cancel);
            if (code == 401) { error = "Chave do SteamGridDB inválida"; return; }
            if (code != 200) { error = "Sem conexão com o SteamGridDB"; return; }
            const char* p = body.c_str();
            JVal root = jsonParse(p);
            const JVal* data = root.get("data");
            if (data)
                for (const JVal& e : data->arr) {
                    const JVal *i = e.get("id"), *n = e.get("name");
                    if (i && n && games.size() < 20) games.push_back({i->str, n->str});
                }
            if (games.empty()) { noImage = true; return; }
            if (games.size() > 1) return;  // o usuario escolhe o jogo certo
            gameId = games[0].first;
        }
        std::string url = api + (logo ? "/logos/game/" + gameId + "?mimes=image/png"
                                 : hero ? "/heroes/game/" + gameId + "?mimes=image/png,image/jpeg"
                                        : "/grids/game/" + gameId + "?dimensions=512x512,1024x1024&mimes=image/png,image/jpeg");
        url += "&types=static&nsfw=false&humor=false&limit=15&page=" + std::to_string(page);
        code = httpGet(url, key, body, &cancel);
        if (code == 401) { error = "Chave do SteamGridDB inválida"; return; }
        if (code != 200 && code != 404) { error = "Falha ao listar as imagens"; return; }
        const char* p = nullptr;
        const JVal* data = nullptr;
        p = body.c_str();
        JVal list = jsonParse(p);
        data = list.get("data");
        if (!data) { noImage = true; return; }
        for (const JVal& e : data->arr) {
            if (results.size() >= 15 || SDL_AtomicGet(&cancel)) break;
            const JVal *u = e.get("url"), *t = e.get("thumb");
            if (!u || !t) continue;
            std::string img;
            if (httpGet(t->str, "", img, &cancel) != 200) continue;
            ArtChoice a;
            a.source = u->str;
            a.surf = shrink(loadSurfaceFromMem(img.data(), img.size()), 420);
            if (a.surf) results.push_back(a);
        }
        if (results.empty()) noImage = true;
    }

    void save() {
        std::string img;
        if (source.compare(0, 4, "http") == 0) {
            if (httpGet(source, "", img, &cancel) != 200) { error = "Falha no download"; return; }
        } else {
            FILE* f = fopen(source.c_str(), "rb");
            if (!f) { error = "Não foi possível abrir a imagem"; return; }
            char buf[16384];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
                if (memWrite(buf, 1, n, &img) != n) {
                    fclose(f);
                    error = "Imagem grande demais";
                    return;
                }
            }
            bool readErr = ferror(f) != 0;
            fclose(f);
            if (readErr || img.empty()) { error = "Não foi possível abrir a imagem"; return; }
        }
        ext = detectImageExt(img.data(), img.size());
        if (ext.empty()) { error = "Formato de imagem não suportado"; return; }
        SDL_Surface* test = loadSurfaceFromMem(img.data(), img.size());
        if (!test) { error = "Formato de imagem não suportado"; return; }
        SDL_FreeSurface(test);
        FILE* f = fopen(dest.c_str(), "wb");
        if (!f) { error = "Não foi possível salvar no cartão SD"; return; }
        bool ok = fwrite(img.data(), 1, img.size(), f) == img.size();
        ok = fclose(f) == 0 && ok;
        if (!ok) { remove(dest.c_str()); error = "Não foi possível salvar no cartão SD"; }
    }

    static int run(void* arg) {
        Job* j = (Job*)arg;
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1U << 1);
        if (j->apply) j->save();
        else j->search();
        SDL_AtomicSet(&j->done, 1);
        return 0;
    }

    void start() {
        if (busy()) return;
        SDL_AtomicSet(&done, 0);
        SDL_AtomicSet(&cancel, 0);
        ext.clear();
        error.clear();
        results.clear();
        games.clear();
        noImage = false;
        thread = SDL_CreateThreadWithStackSize(run, "arte", 512 * 1024, this);
    }
    bool busy() const { return thread != nullptr; }
    bool finished() {
        if (!thread || !SDL_AtomicGet(&done)) return false;
        SDL_WaitThread(thread, nullptr);
        thread = nullptr;
        return true;
    }
};
static Job gJob;

// ============================================================================
//  Criptografia pura C++17: SHA-256, Base64/Base64URL, RSA-2048 OAEP-SHA256
//  (Zero dependencias externas — compila direto no Makefile atual!)
// ============================================================================
static std::string b64Encode(const uint8_t* data, size_t len, bool urlSafe = false, bool pad = true) {
    static const char stdT[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char urlT[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const char* tbl = urlSafe ? urlT : stdT;
    std::string out;
    out.reserve((len + 2) / 3 * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < len) v |= (uint32_t)data[i + 2];
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        if (i + 1 < len) out.push_back(tbl[(v >> 6) & 63]);
        else if (pad) out.push_back('=');
        if (i + 2 < len) out.push_back(tbl[v & 63]);
        else if (pad) out.push_back('=');
    }
    return out;
}

static std::vector<uint8_t> b64Decode(const std::string& in) {
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::vector<uint8_t> out;
    out.reserve(in.size() * 3 / 4);
    uint32_t buf = 0;
    int bits = 0;
    for (unsigned char c : in) {
        int d = val(c);
        if (d < 0) { if (c == '=') break; continue; }
        buf = (buf << 6) | (uint32_t)d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((uint8_t)((buf >> bits) & 0xFF));
        }
    }
    return out;
}

static void sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    auto ror = [](uint32_t x, int n) -> uint32_t { return (x >> n) | (x << (32 - n)); };
    uint32_t h[8] = {
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
        0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
    };
    size_t padLen = ((len + 9 + 63) / 64) * 64;
    std::vector<uint8_t> msg(padLen, 0);
    if (len) std::memcpy(msg.data(), data, len);
    msg[len] = 0x80;
    uint64_t bitLen = (uint64_t)len * 8;
    for (int i = 0; i < 8; i++) msg[padLen - 1 - i] = (uint8_t)(bitLen >> (i * 8));

    for (size_t off = 0; off < padLen; off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)msg[off + i * 4] << 24) | ((uint32_t)msg[off + i * 4 + 1] << 16) |
                   ((uint32_t)msg[off + i * 4 + 2] << 8) | msg[off + i * 4 + 3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)h[i];
    }
}

static void mgf1Sha256(const uint8_t* seed, size_t seedLen, uint8_t* mask, size_t maskLen) {
    std::vector<uint8_t> buf(seedLen + 4);
    if (seedLen) std::memcpy(buf.data(), seed, seedLen);
    uint8_t digest[32];
    size_t pos = 0;
    for (uint32_t ctr = 0; pos < maskLen; ctr++) {
        buf[seedLen] = (uint8_t)(ctr >> 24);
        buf[seedLen + 1] = (uint8_t)(ctr >> 16);
        buf[seedLen + 2] = (uint8_t)(ctr >> 8);
        buf[seedLen + 3] = (uint8_t)ctr;
        sha256(buf.data(), buf.size(), digest);
        size_t take = std::min((size_t)32, maskLen - pos);
        std::memcpy(mask + pos, digest, take);
        pos += take;
    }
}

struct BigU {
    std::vector<uint64_t> d; // little-endian
    BigU() {}
    explicit BigU(uint64_t v) { if (v) d.push_back(v); }
    void trim() { while (!d.empty() && d.back() == 0) d.pop_back(); }
    bool isZero() const { return d.empty(); }
    bool isOdd() const { return !d.empty() && (d[0] & 1); }
    size_t bitLen() const {
        if (d.empty()) return 0;
        return (d.size() - 1) * 64 + (64 - (size_t)__builtin_clzll(d.back()));
    }
    bool getBit(size_t i) const {
        size_t w = i >> 6;
        return w < d.size() && ((d[w] >> (i & 63)) & 1);
    }
    static int cmp(const BigU& a, const BigU& b) {
        if (a.d.size() != b.d.size()) return a.d.size() < b.d.size() ? -1 : 1;
        for (size_t i = a.d.size(); i-- > 0;)
            if (a.d[i] != b.d[i]) return a.d[i] < b.d[i] ? -1 : 1;
        return 0;
    }
    static BigU add(const BigU& a, const BigU& b) {
        BigU r;
        size_t n = std::max(a.d.size(), b.d.size());
        r.d.resize(n + 1, 0);
        __uint128_t carry = 0;
        for (size_t i = 0; i < n; i++) {
            __uint128_t s = carry + (i < a.d.size() ? a.d[i] : 0) + (i < b.d.size() ? b.d[i] : 0);
            r.d[i] = (uint64_t)s;
            carry = s >> 64;
        }
        r.d[n] = (uint64_t)carry;
        r.trim();
        return r;
    }
    static BigU sub(const BigU& a, const BigU& b) {
        BigU r;
        r.d.resize(a.d.size(), 0);
        __int128_t borrow = 0;
        for (size_t i = 0; i < a.d.size(); i++) {
            __int128_t v = (__int128_t)a.d[i] - (i < b.d.size() ? (__int128_t)b.d[i] : 0) - borrow;
            if (v < 0) { v += ((__int128_t)1 << 64); borrow = 1; } else borrow = 0;
            r.d[i] = (uint64_t)v;
        }
        r.trim();
        return r;
    }
    static BigU mul(const BigU& a, const BigU& b) {
        if (a.isZero() || b.isZero()) return BigU();
        BigU r;
        r.d.assign(a.d.size() + b.d.size(), 0);
        for (size_t i = 0; i < a.d.size(); i++) {
            __uint128_t carry = 0;
            for (size_t j = 0; j < b.d.size(); j++) {
                __uint128_t cur = (__uint128_t)a.d[i] * b.d[j] + r.d[i + j] + carry;
                r.d[i + j] = (uint64_t)cur;
                carry = cur >> 64;
            }
            r.d[i + b.d.size()] += (uint64_t)carry;
        }
        r.trim();
        return r;
    }
    static uint64_t modSmall(const BigU& a, uint64_t m) {
        __uint128_t r = 0;
        for (size_t i = a.d.size(); i-- > 0;) r = ((r << 64) | a.d[i]) % m;
        return (uint64_t)r;
    }
    static BigU mod(const BigU& a, const BigU& m) {
        if (cmp(a, m) < 0) return a;
        BigU r;
        size_t mb = a.bitLen();
        for (size_t i = mb; i-- > 0;) {
            uint64_t carry = (uint64_t)a.getBit(i);
            for (size_t k = 0; k < r.d.size(); k++) {
                uint64_t nc = r.d[k] >> 63;
                r.d[k] = (r.d[k] << 1) | carry;
                carry = nc;
            }
            if (carry) r.d.push_back(carry);
            r.trim();
            if (cmp(r, m) >= 0) r = sub(r, m);
        }
        return r;
    }
    static BigU divmod(const BigU& a, const BigU& m, BigU& rem) {
        BigU q;
        rem = BigU();
        if (cmp(a, m) < 0) { rem = a; return q; }
        q.d.assign(a.d.size(), 0);
        size_t mb = a.bitLen();
        for (size_t i = mb; i-- > 0;) {
            uint64_t carry = (uint64_t)a.getBit(i);
            for (size_t k = 0; k < rem.d.size(); k++) {
                uint64_t nc = rem.d[k] >> 63;
                rem.d[k] = (rem.d[k] << 1) | carry;
                carry = nc;
            }
            if (carry) rem.d.push_back(carry);
            rem.trim();
            if (cmp(rem, m) >= 0) {
                rem = sub(rem, m);
                q.d[i >> 6] |= (1ULL << (i & 63));
            }
        }
        q.trim();
        return q;
    }
    static uint64_t inv64(uint64_t n) {
        uint64_t inv = 1;
        for (int i = 0; i < 6; i++) inv *= 2 - n * inv;
        return 0 - inv;
    }
    static BigU modInv(const BigU& a, const BigU& m) {
        BigU r0 = m, r1 = mod(a, m);
        BigU s0(0), s1(1);
        bool neg0 = false, neg1 = false;
        while (!r1.isZero()) {
            BigU rem;
            BigU q = divmod(r0, r1, rem);
            r0 = r1; r1 = rem;
            BigU qs = mul(q, s1);
            BigU s2; bool neg2 = false;
            if (neg0 == neg1) {
                if (cmp(s0, qs) >= 0) { s2 = sub(s0, qs); neg2 = neg0; }
                else { s2 = sub(qs, s0); neg2 = !neg0; }
            } else {
                s2 = add(s0, qs);
                neg2 = neg0;
            }
            s0 = s1; neg0 = neg1;
            s1 = s2; neg1 = neg2;
        }
        if (neg0 && !s0.isZero()) return sub(m, mod(s0, m));
        return mod(s0, m);
    }
    static BigU fromBytesBE(const uint8_t* p, size_t len) {
        BigU r;
        size_t nw = (len + 7) / 8;
        r.d.assign(nw, 0);
        for (size_t i = 0; i < len; i++) {
            size_t bi = len - 1 - i;
            r.d[bi >> 3] |= ((uint64_t)p[i]) << ((bi & 7) * 8);
        }
        r.trim();
        return r;
    }
    std::vector<uint8_t> toBytesBE(size_t fixedLen = 0) const {
        size_t bl = bitLen();
        size_t need = (bl + 7) / 8;
        size_t len = fixedLen > 0 ? fixedLen : std::max((size_t)1, need);
        std::vector<uint8_t> out(len, 0);
        for (size_t i = 0; i < len && i < d.size() * 8; i++)
            out[len - 1 - i] = (uint8_t)(d[i >> 3] >> ((i & 7) * 8));
        return out;
    }
};

struct Mont {
    std::vector<uint64_t> n;
    BigU mMod, r2;
    size_t k = 0;
    uint64_t n0 = 0;
    void init(const BigU& mod) {
        mMod = mod;
        n = mod.d;
        k = n.size();
        n0 = BigU::inv64(n[0]);
        BigU r;
        r.d.assign(2 * k + 1, 0);
        r.d[2 * k] = 1;
        r2 = BigU::mod(r, mod);
        r2.d.resize(k, 0);
    }
    std::vector<uint64_t> mul(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) const {
        std::vector<uint64_t> t(k + 2, 0);
        for (size_t i = 0; i < k; i++) {
            __uint128_t c = 0;
            for (size_t j = 0; j < k; j++) {
                __uint128_t s = (__uint128_t)t[j] + (__uint128_t)a[i] * b[j] + c;
                t[j] = (uint64_t)s;
                c = s >> 64;
            }
            __uint128_t s = (__uint128_t)t[k] + c;
            t[k] = (uint64_t)s;
            t[k + 1] = (uint64_t)(s >> 64);
            uint64_t m = t[0] * n0;
            c = ((__uint128_t)t[0] + (__uint128_t)m * n[0]) >> 64;
            for (size_t j = 1; j < k; j++) {
                __uint128_t s2 = (__uint128_t)t[j] + (__uint128_t)m * n[j] + c;
                t[j - 1] = (uint64_t)s2;
                c = s2 >> 64;
            }
            __uint128_t s2 = (__uint128_t)t[k] + c;
            t[k - 1] = (uint64_t)s2;
            t[k] = (uint64_t)((__uint128_t)t[k + 1] + (s2 >> 64));
            t[k + 1] = 0;
        }
        bool ge = t[k] != 0;
        if (!ge) {
            for (size_t i = k; i-- > 0;) {
                if (t[i] != n[i]) { ge = t[i] > n[i]; break; }
                if (i == 0) ge = true;
            }
        }
        if (ge) {
            __int128_t borrow = 0;
            for (size_t i = 0; i < k; i++) {
                __int128_t v = (__int128_t)t[i] - (__int128_t)n[i] - borrow;
                if (v < 0) { v += ((__int128_t)1 << 64); borrow = 1; } else borrow = 0;
                t[i] = (uint64_t)v;
            }
        }
        t.resize(k);
        return t;
    }
    std::vector<uint64_t> toMont(const BigU& x) const {
        BigU b = BigU::mod(x, mMod);
        b.d.resize(k, 0);
        return mul(b.d, r2.d);
    }
    BigU pow(const BigU& base, const BigU& exp) const {
        BigU b0 = BigU::mod(base, mMod);
        b0.d.resize(k, 0);
        std::vector<uint64_t> one(k, 0); one[0] = 1;
        std::vector<uint64_t> bm = mul(b0.d, r2.d);
        std::vector<uint64_t> res = mul(one, r2.d);
        size_t bl = exp.bitLen();
        for (size_t i = bl; i-- > 0;) {
            res = mul(res, res);
            if (exp.getBit(i)) res = mul(res, bm);
        }
        res = mul(res, one);
        BigU out; out.d = res; out.trim();
        return out;
    }
};

struct Rsa2048 {
    BigU n, e, p, q, dp, dq, qinv;
    Mont montP, montQ;
    std::string spkiB64;

    static bool isProbablePrime(const BigU& n) {
        if (!n.isOdd()) return false;
        BigU one(1), n1 = BigU::sub(n, one), d = n1;
        int s = 0;
        while (!d.isOdd()) {
            uint64_t c = 0;
            for (size_t i = d.d.size(); i-- > 0;) {
                uint64_t nc = d.d[i] & 1;
                d.d[i] = (d.d[i] >> 1) | (c << 63);
                c = nc;
            }
            d.trim();
            s++;
        }
        Mont mont;
        mont.init(n);
        std::vector<uint64_t> oneM = mont.toMont(one), n1M = mont.toMont(n1);
        static const uint64_t bases[8] = {2, 3, 5, 7, 11, 13, 17, 19};
        for (uint64_t a : bases) {
            std::vector<uint64_t> am = mont.toMont(BigU(a));
            std::vector<uint64_t> x = oneM;
            size_t bl = d.bitLen();
            for (size_t i = bl; i-- > 0;) {
                x = mont.mul(x, x);
                if (d.getBit(i)) x = mont.mul(x, am);
            }
            if (x == oneM || x == n1M) continue;
            bool comp = true;
            for (int r = 1; r < s; r++) {
                x = mont.mul(x, x);
                if (x == n1M) { comp = false; break; }
            }
            if (comp) return false;
        }
        return true;
    }

    static BigU genPrime1024() {
        static const uint16_t sp[] = {
            3,5,7,11,13,17,19,23,29,31,37,41,43,47,53,59,61,67,71,73,79,83,89,97,
            101,103,107,109,113,127,131,137,139,149,151,157,163,167,173,179,181,191,193,197,199,
            211,223,227,229,233,239,241,251,257,263,269,271,277,281,283,293,307,311,313,317,331,337,347,349,
            353,359,367,373,379,383,389,397,401,409,419,421,431,433,439,443,449,457,461,463,467,479,487,491,499,
            503,509,521,523,541,547,557,563,569,571,577,587,593,599,601,607,613,617,619,631,641,643,647,653,659
        };
        constexpr size_t nSp = sizeof(sp) / sizeof(sp[0]);
        uint64_t rems[nSp];
        uint8_t buf[128];
        while (true) {
            randomGet(buf, sizeof(buf));
            buf[0] |= 0xC0;
            buf[127] |= 0x01;
            BigU base = BigU::fromBytesBE(buf, sizeof(buf));
            for (size_t i = 0; i < nSp; i++) rems[i] = BigU::modSmall(base, sp[i]);
            uint64_t rE = BigU::modSmall(base, 65537);
            for (uint64_t step = 0; step < 2048; step++) {
                uint64_t add2 = step * 2;
                if ((rE + add2) % 65537 == 1) continue;
                bool ok = true;
                for (size_t i = 0; i < nSp; i++) {
                    if ((rems[i] + add2) % sp[i] == 0) { ok = false; break; }
                }
                if (!ok) continue;
                BigU cand = BigU::add(base, BigU(add2));
                if (isProbablePrime(cand)) return cand;
            }
        }
    }

    static void derLen(std::vector<uint8_t>& out, size_t len) {
        if (len < 128) out.push_back((uint8_t)len);
        else if (len < 256) { out.push_back(0x81); out.push_back((uint8_t)len); }
        else { out.push_back(0x82); out.push_back((uint8_t)(len >> 8)); out.push_back((uint8_t)len); }
    }
    static void derInt(std::vector<uint8_t>& out, const std::vector<uint8_t>& be) {
        size_t st = 0;
        while (st + 1 < be.size() && be[st] == 0) st++;
        bool pad0 = (be[st] & 0x80) != 0;
        out.push_back(0x02);
        derLen(out, (be.size() - st) + (pad0 ? 1 : 0));
        if (pad0) out.push_back(0x00);
        out.insert(out.end(), be.begin() + st, be.end());
    }

    void generate() {
        e = BigU(65537);
        p = genPrime1024();
        do { q = genPrime1024(); } while (BigU::cmp(p, q) == 0);
        if (BigU::cmp(p, q) < 0) std::swap(p, q);
        n = BigU::mul(p, q);
        BigU p1 = BigU::sub(p, BigU(1));
        BigU q1 = BigU::sub(q, BigU(1));
        dp = BigU::modInv(e, p1);
        dq = BigU::modInv(e, q1);
        qinv = BigU::modInv(q, p);
        montP.init(p);
        montQ.init(q);

        std::vector<uint8_t> rsaPub;
        derInt(rsaPub, n.toBytesBE());
        derInt(rsaPub, e.toBytesBE());
        std::vector<uint8_t> seqPub;
        seqPub.push_back(0x30); derLen(seqPub, rsaPub.size());
        seqPub.insert(seqPub.end(), rsaPub.begin(), rsaPub.end());

        std::vector<uint8_t> bitStr;
        bitStr.push_back(0x00);
        bitStr.insert(bitStr.end(), seqPub.begin(), seqPub.end());

        static const uint8_t algId[] = {
            0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00
        };
        std::vector<uint8_t> inner;
        inner.insert(inner.end(), algId, algId + sizeof(algId));
        inner.push_back(0x03); derLen(inner, bitStr.size());
        inner.insert(inner.end(), bitStr.begin(), bitStr.end());

        std::vector<uint8_t> spki;
        spki.push_back(0x30); derLen(spki, inner.size());
        spki.insert(spki.end(), inner.begin(), inner.end());
        spkiB64 = b64Encode(spki.data(), spki.size(), false, true);
    }

    bool decryptOaepSha256(const std::string& ctB64, std::vector<uint8_t>& outMsg) const {
        std::vector<uint8_t> ct = b64Decode(ctB64);
        const size_t k = 256, hLen = 32;
        if (ct.size() != k) return false;
        BigU c = BigU::fromBytesBE(ct.data(), ct.size());
        if (BigU::cmp(c, n) >= 0) return false;
        BigU m1 = montP.pow(c, dp);
        BigU m2 = montQ.pow(c, dq);
        BigU m2p = BigU::mod(m2, p);
        BigU diff = BigU::cmp(m1, m2p) >= 0 ? BigU::sub(m1, m2p) : BigU::sub(BigU::add(m1, p), m2p);
        BigU h = BigU::mod(BigU::mul(qinv, diff), p);
        BigU m = BigU::add(m2, BigU::mul(h, q));
        std::vector<uint8_t> em = m.toBytesBE(k);

        if (em[0] != 0x00) return false;
        uint8_t maskedSeed[hLen], seedMask[hLen], seed[hLen];
        std::memcpy(maskedSeed, em.data() + 1, hLen);
        const size_t dbLen = k - hLen - 1;
        std::vector<uint8_t> maskedDb(em.begin() + 1 + hLen, em.end());
        std::vector<uint8_t> dbMask(dbLen), db(dbLen);
        mgf1Sha256(maskedDb.data(), dbLen, seedMask, hLen);
        for (size_t i = 0; i < hLen; i++) seed[i] = maskedSeed[i] ^ seedMask[i];
        mgf1Sha256(seed, hLen, dbMask.data(), dbLen);
        for (size_t i = 0; i < dbLen; i++) db[i] = maskedDb[i] ^ dbMask[i];

        uint8_t lHash[hLen];
        sha256((const uint8_t*)"", 0, lHash);
        if (std::memcmp(db.data(), lHash, hLen) != 0) return false;
        size_t i = hLen;
        while (i < dbLen && db[i] == 0x00) i++;
        if (i >= dbLen || db[i] != 0x01) return false;
        outMsg.assign(db.begin() + i + 1, db.end());
        return true;
    }
};

static std::string jsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) continue;
        else o += (char)c;
    }
    return o;
}

static const char* DISCORD_UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

static const std::string& discordSuperProps() {
    static std::string cached;
    if (cached.empty()) {
        const std::string props =
            std::string("{\"os\":\"Windows\",\"browser\":\"Chrome\",\"device\":\"\",\"system_locale\":\"pt-BR\",")
            + "\"browser_user_agent\":\"" + DISCORD_UA + "\","
            + "\"browser_version\":\"131.0.0.0\",\"os_version\":\"10\","
            + "\"referrer\":\"\",\"referring_domain\":\"\","
            + "\"referrer_current\":\"\",\"referring_domain_current\":\"\","
            + "\"release_channel\":\"stable\",\"client_build_number\":346580,"
            + "\"client_event_source\":null}";
        cached = b64Encode((const uint8_t*)props.data(), props.size(), false, true);
    }
    return cached;
}

static std::string sanitizeDiscordToken(std::string s) {
    // remove aspas, espacos e quebras de linha
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        if (ch == '"' || ch == '\'' || ch == '\r' || ch == '\n') continue;
        out.push_back(ch);
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '\t')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    // remove prefixo Bearer (case-insensitive)
    if (out.size() > 7) {
        std::string pfx = out.substr(0, 7);
        for (char& c : pfx) if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
        if (pfx == "bearer ") {
            out.erase(0, 7);
            while (!out.empty() && (out.front() == ' ' || out.front() == '\t')) out.erase(out.begin());
        }
    }
    return out;
}

static long discordHttp(const std::string& method, const std::string& url, const std::string& token,
                        const std::string& jsonBody, std::string& out, SDL_atomic_t* cancel,
                        const std::string& fingerprint = "") {
    out.clear();
    CURL* c = curl_easy_init();
    if (!c) return 0;
    curl_slist* h = nullptr;
    std::string cleanTok = token.empty() ? "" : sanitizeDiscordToken(token);
    if (!cleanTok.empty()) {
        // Requisicoes autenticadas limpas: evita rejeicao 401/403 por fingerprint/build desatualizado
        h = curl_slist_append(h, ("Authorization: " + cleanTok).c_str());
        h = curl_slist_append(h, "Accept: application/json");
        h = curl_slist_append(h, "Content-Type: application/json");
    } else {
        // Fluxo publico Remote Auth v2 (login por QR Code)
        if (!fingerprint.empty()) h = curl_slist_append(h, ("X-Fingerprint: " + fingerprint).c_str());
        h = curl_slist_append(h, "Accept: */*");
        h = curl_slist_append(h, "Accept-Language: pt-BR,pt;q=0.9,en-US;q=0.8,en;q=0.7");
        h = curl_slist_append(h, "Origin: https://discord.com");
        h = curl_slist_append(h, "Referer: https://discord.com/login");
        h = curl_slist_append(h, "X-Discord-Locale: pt-BR");
        h = curl_slist_append(h, ("X-Super-Properties: " + discordSuperProps()).c_str());
        h = curl_slist_append(h, "Sec-Fetch-Dest: empty");
        h = curl_slist_append(h, "Sec-Fetch-Mode: cors");
        h = curl_slist_append(h, "Sec-Fetch-Site: same-origin");
        if (!jsonBody.empty()) h = curl_slist_append(h, "Content-Type: application/json");
    }
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, memWrite);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, DISCORD_UA);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, cancelCb);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, cancel);
    if (method == "POST") {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, jsonBody.c_str());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)jsonBody.size());
    }
    long code = 0;
    if (curl_easy_perform(c) == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    curl_slist_free_all(h);
    return code;
}

// WebSocket RFC 6455 sobre libcurl CONNECT_ONLY (usa TLS nativo do Switch ssl:)
struct CurlWs {
    CURL* curl = nullptr;
    std::vector<uint8_t> rx;
    bool open = false;

    bool sendAll(const uint8_t* data, size_t len, SDL_atomic_t* cancel) {
        size_t sent = 0;
        while (sent < len && (!cancel || !SDL_AtomicGet(cancel))) {
            size_t n = 0;
            CURLcode rc = curl_easy_send(curl, data + sent, len - sent, &n);
            if (rc == CURLE_OK) sent += n;
            else if (rc == CURLE_AGAIN) SDL_Delay(15);
            else return false;
        }
        return sent == len;
    }

    bool connect(const char* host, const char* path, const char* origin, SDL_atomic_t* cancel) {
        close();
        curl = curl_easy_init();
        if (!curl) return false;
        std::string url = std::string("https://") + host + path;
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, cancelCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, cancel);
        if (curl_easy_perform(curl) != CURLE_OK) { close(); return false; }

        uint8_t kb[16];
        randomGet(kb, sizeof(kb));
        std::string wsKey = b64Encode(kb, sizeof(kb), false, true);
        std::string req = std::string("GET ") + path + " HTTP/1.1\r\n"
                        + "Host: " + host + "\r\n"
                        + "Upgrade: websocket\r\n"
                        + "Connection: Upgrade\r\n"
                        + "Origin: " + origin + "\r\n"
                        + "Sec-WebSocket-Key: " + wsKey + "\r\n"
                        + "Sec-WebSocket-Version: 13\r\n"
                        + "User-Agent: " + DISCORD_UA + "\r\n\r\n";
        if (!sendAll((const uint8_t*)req.data(), req.size(), cancel)) { close(); return false; }

        std::string hdr;
        uint8_t buf[2048];
        Uint32 deadline = SDL_GetTicks() + 10000;
        while (SDL_GetTicks() < deadline && (!cancel || !SDL_AtomicGet(cancel))) {
            size_t n = 0;
            CURLcode rc = curl_easy_recv(curl, buf, sizeof(buf), &n);
            if (rc == CURLE_OK && n > 0) {
                hdr.append((char*)buf, n);
                size_t end = hdr.find("\r\n\r\n");
                if (end != std::string::npos) {
                    if (hdr.find(" 101 ") == std::string::npos) { close(); return false; }
                    if (end + 4 < hdr.size())
                        rx.assign(hdr.begin() + end + 4, hdr.end());
                    open = true;
                    return true;
                }
            } else if (rc == CURLE_AGAIN) SDL_Delay(20);
            else { close(); return false; }
        }
        close();
        return false;
    }

    bool sendFrame(uint8_t opcode, const uint8_t* payload, size_t len, SDL_atomic_t* cancel) {
        if (!open || !curl) return false;
        std::vector<uint8_t> fr;
        fr.reserve(len + 14);
        fr.push_back((uint8_t)(0x80 | (opcode & 0x0F)));
        if (len < 126) fr.push_back((uint8_t)(0x80 | len));
        else if (len <= 0xFFFF) {
            fr.push_back(0x80 | 126);
            fr.push_back((uint8_t)(len >> 8));
            fr.push_back((uint8_t)(len & 0xFF));
        } else {
            fr.push_back(0x80 | 127);
            for (int i = 7; i >= 0; i--) fr.push_back((uint8_t)((uint64_t)len >> (i * 8)));
        }
        uint8_t mask[4];
        randomGet(mask, 4);
        fr.insert(fr.end(), mask, mask + 4);
        for (size_t i = 0; i < len; i++) fr.push_back((uint8_t)(payload[i] ^ mask[i & 3]));
        return sendAll(fr.data(), fr.size(), cancel);
    }

    bool sendText(const std::string& msg, SDL_atomic_t* cancel) {
        return sendFrame(0x1, (const uint8_t*)msg.data(), msg.size(), cancel);
    }

    // 1 = mensagem recebida, 0 = sem dados ainda, -1 = desconectado
    int pollText(std::string& out, SDL_atomic_t* cancel) {
        if (!open || !curl) return -1;
        uint8_t buf[4096];
        size_t n = 0;
        CURLcode rc = curl_easy_recv(curl, buf, sizeof(buf), &n);
        if (rc == CURLE_OK) {
            if (n == 0) { close(); return -1; }
            rx.insert(rx.end(), buf, buf + n);
        } else if (rc != CURLE_AGAIN) {
            close();
            return -1;
        }
        while (rx.size() >= 2) {
            uint8_t op = rx[0] & 0x0F;
            bool masked = (rx[1] & 0x80) != 0;
            uint64_t plen = rx[1] & 0x7F;
            size_t off = 2;
            if (plen == 126) {
                if (rx.size() < 4) return 0;
                plen = ((uint64_t)rx[2] << 8) | rx[3];
                off = 4;
            } else if (plen == 127) {
                if (rx.size() < 10) return 0;
                plen = 0;
                for (int i = 0; i < 8; i++) plen = (plen << 8) | rx[2 + i];
                off = 10;
            }
            if (masked) off += 4;
            if (plen > 2 * 1024 * 1024) { close(); return -1; }
            if (rx.size() < off + (size_t)plen) return 0;
            std::string body;
            body.resize((size_t)plen);
            for (size_t i = 0; i < (size_t)plen; i++)
                body[i] = (char)(masked ? (rx[off + i] ^ rx[off - 4 + (i & 3)]) : rx[off + i]);
            rx.erase(rx.begin(), rx.begin() + off + (size_t)plen);
            if (op == 0x8) { close(); return -1; }
            if (op == 0x9) { sendFrame(0xA, (const uint8_t*)body.data(), body.size(), cancel); continue; }
            if (op == 0xA) continue;
            if (op == 0x1 || op == 0x2) { out.swap(body); return 1; }
        }
        return 0;
    }

    void close() {
        if (curl) { curl_easy_cleanup(curl); curl = nullptr; }
        rx.clear();
        open = false;
    }
    ~CurlWs() { close(); }
};

// ============================================================================
//  Discord: Remote Auth v2 (QR real) + cliente completo (DMs, servidores, chat)
// ============================================================================
struct DiscEntry {
    std::string id, name, sub, lastMsgId;
    bool isDm = false;
};
struct DiscMsg {
    std::string author, time, content, id;
};
struct DiscAccount {
    std::string name, token;
};

struct Discord {
    bool curlReady = false;
    bool richPresence = true;
    bool connected = false;
    bool authRunning = false;
    bool clientBusy = false;
    std::string token;
    std::string username;
    std::string status = "Pressione A para gerar o QR Code";
    QrCode qr;
    std::string qrText;
    bool hasQr = false;

    // Cliente completo no Switch
    int col = 0;                 // 0 = servidores/DMs, 1 = canais, 2 = chat
    int guildSel = 0;            // 0 = Mensagens Diretas, 1..N = guilds
    int chanSel = 0;
    int chatScroll = 0;          // 0 = mensagens mais recentes
    std::string activeGuildId, activeChanId, activeChanName = "Selecione um canal";
    std::vector<DiscEntry> guilds;
    std::vector<DiscEntry> channels;
    std::vector<DiscMsg> messages;
    Uint32 nextRefreshMs = 0;

    // Threads de Remote Auth e API
    SDL_Thread* authThread = nullptr;
    SDL_Thread* apiThread = nullptr;
    SDL_mutex* mtx = nullptr;
    SDL_atomic_t authDone, authCancel, apiDone, apiCancel;

    // Shared auth (mtx)
    std::string shStatus, shQrUrl, shToken, shUser;
    bool shQrDirty = false, shGotToken = false, shAuthOk = false;

    // Shared API (mtx)
    enum ApiOp { API_NONE, API_HOME, API_CHANNELS, API_MESSAGES, API_SEND };
    ApiOp apiOp = API_NONE;
    std::string apiToken, apiTargetId, apiText, apiReply, apiError, apiUser;

    // Contas salvas neste console e menu de contas
    std::vector<DiscAccount> accounts;
    bool accountsOpen = false;
    int accountSel = 0;
    std::vector<DiscEntry> apiGuilds, apiChannels;
    std::vector<DiscMsg> apiMsgs;
    bool apiAuthOk = false;

    static std::string readTrimmedFile(const char* path) {
        FILE* f = fopen(path, "r");
        if (!f) return "";
        char buf[512] = {0};
        if (!fgets(buf, sizeof(buf), f)) buf[0] = 0;
        fclose(f);
        std::string s(buf);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
        size_t st = 0;
        while (st < s.size() && (s[st] == ' ' || s[st] == '\t')) st++;
        return s.substr(st);
    }
    static bool writeTextFile(const char* path, const std::string& val) {
        FILE* f = fopen(path, "w");
        if (!f) return false;
        bool ok = fputs(val.c_str(), f) >= 0;
        return fclose(f) == 0 && ok;
    }
    void saveCfg() { writeTextFile(BASE_DIR "/discord_cfg.txt", richPresence ? "1\n" : "0\n"); }

    void setAuthStatus(const std::string& s) {
        SDL_LockMutex(mtx);
        shStatus = s;
        SDL_UnlockMutex(mtx);
    }

    static int remoteAuthRun(void* arg) {
        Discord* d = (Discord*)arg;
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1U << 1);
        d->setAuthStatus("Gerando chaves RSA-2048 seguras...");
        Rsa2048 rsa;
        rsa.generate();
        if (SDL_AtomicGet(&d->authCancel)) { SDL_AtomicSet(&d->authDone, 1); return 0; }

        d->setAuthStatus("Preparando sessão segura do Discord...");
        std::string sessionFp;
        {
            std::string expBody;
            if (discordHttp("GET", "https://discord.com/api/v9/experiments", "", "", expBody, &d->authCancel) == 200) {
                const char* ep = expBody.c_str();
                JVal exp = jsonParse(ep);
                const JVal* fpv = exp.get("fingerprint");
                if (fpv && !fpv->str.empty() && fpv->str != "null") sessionFp = fpv->str;
            }
        }
        if (SDL_AtomicGet(&d->authCancel)) { SDL_AtomicSet(&d->authDone, 1); return 0; }

        d->setAuthStatus("Conectando ao servidor do Discord...");
        CurlWs ws;
        if (!ws.connect("remote-auth-gateway.discord.gg", "/?v=2", "https://discord.com", &d->authCancel)) {
            d->setAuthStatus("Falha ao conectar no Remote Auth do Discord");
            SDL_AtomicSet(&d->authDone, 1);
            return 0;
        }

        Uint32 hbInterval = 41250;
        Uint32 nextHb = SDL_GetTicks() + hbInterval;
        Uint32 expireAt = SDL_GetTicks() + 115000;
        while (!SDL_AtomicGet(&d->authCancel) && SDL_GetTicks() < expireAt) {
            if (SDL_GetTicks() >= nextHb) {
                ws.sendText("{\"op\":\"heartbeat\"}", &d->authCancel);
                nextHb = SDL_GetTicks() + hbInterval;
            }
            std::string msg;
            int r = ws.pollText(msg, &d->authCancel);
            if (r < 0) {
                d->setAuthStatus("Conexão encerrada. Pressione A para novo QR");
                break;
            }
            if (r == 0) { SDL_Delay(35); continue; }

            const char* p = msg.c_str();
            JVal root = jsonParse(p);
            const JVal* opV = root.get("op");
            if (!opV) continue;
            const std::string& op = opV->str;

            if (op == "hello") {
                const JVal* hbi = root.get("heartbeat_interval");
                if (hbi) {
                    int v = atoi(hbi->str.c_str());
                    if (v > 2000) hbInterval = (Uint32)v;
                }
                nextHb = SDL_GetTicks() + hbInterval;
                ws.sendText("{\"op\":\"init\",\"encoded_public_key\":\"" + rsa.spkiB64 + "\"}", &d->authCancel);
                d->setAuthStatus("Aguardando QR Code do Discord...");
            } else if (op == "nonce_proof") {
                const JVal* enc = root.get("encrypted_nonce");
                std::vector<uint8_t> dec;
                if (!enc || !rsa.decryptOaepSha256(enc->str, dec)) {
                    d->setAuthStatus("Erro na verificação de segurança (nonce)");
                    break;
                }
                uint8_t hash[32];
                sha256(dec.data(), dec.size(), hash);
                std::string proof = b64Encode(hash, 32, true, false);
                ws.sendText("{\"op\":\"nonce_proof\",\"proof\":\"" + proof + "\"}", &d->authCancel);
            } else if (op == "pending_remote_init") {
                const JVal* fp = root.get("fingerprint");
                if (fp && !fp->str.empty()) {
                    SDL_LockMutex(d->mtx);
                    d->shQrUrl = "https://discord.com/ra/" + fp->str;
                    d->shQrDirty = true;
                    d->shStatus = "Escaneie no app do Discord no celular!";
                    SDL_UnlockMutex(d->mtx);
                }
            } else if (op == "pending_ticket") {
                const JVal* enc = root.get("encrypted_user_payload");
                std::vector<uint8_t> dec;
                std::string uName = "sua conta";
                if (enc && rsa.decryptOaepSha256(enc->str, dec)) {
                    std::string payload((const char*)dec.data(), dec.size());
                    size_t last = payload.rfind(':');
                    if (last != std::string::npos && last + 1 < payload.size()) uName = payload.substr(last + 1);
                }
                d->setAuthStatus("QR lido! Confirme o login no celular (" + uName + ")");
            } else if (op == "pending_login") {
                const JVal* tk = root.get("ticket");
                if (!tk || tk->str.empty()) {
                    d->setAuthStatus("Ticket de login vazio");
                    break;
                }
                d->setAuthStatus("Finalizando login no Switch...");
                std::string body;
                long code = discordHttp("POST", "https://discord.com/api/v9/users/@me/remote-auth/login",
                                        "", "{\"ticket\":\"" + jsonEscape(tk->str) + "\"}", body, &d->authCancel, sessionFp);
                const char* jp = body.c_str();
                JVal res = jsonParse(jp);
                const JVal* encTok = res.get("encrypted_token");
                std::vector<uint8_t> decTok;
                if (code == 200 && encTok && rsa.decryptOaepSha256(encTok->str, decTok)) {
                    std::string finalTok((const char*)decTok.data(), decTok.size());
                    SDL_LockMutex(d->mtx);
                    d->shToken = finalTok;
                    d->shGotToken = true;
                    d->shAuthOk = true;
                    d->shStatus = "Login aprovado! Carregando Discord...";
                    SDL_UnlockMutex(d->mtx);
                } else if (code == 200 && encTok) {
                    d->setAuthStatus("Erro ao descriptografar token RSA. Pressione A");
                } else {
                    const JVal* cap = res.get("captcha_key");
                    const JVal* msgV = res.get("message");
                    const JVal* codV = res.get("code");
                    if (cap || body.find("captcha-required") != std::string::npos || body.find("captcha_sitekey") != std::string::npos) {
                        d->setAuthStatus("Discord pediu CAPTCHA neste QR. Tente A (novo QR) ou Y (token).");
                    } else if (msgV && !msgV->str.empty()) {
                        std::string extra = (codV && !codV->str.empty()) ? (" #" + codV->str) : "";
                        d->setAuthStatus(format("HTTP %ld%s: %s", code, extra.c_str(), msgV->str.c_str()));
                    } else if (!body.empty()) {
                        std::string snip = body.substr(0, std::min<size_t>(96, body.size()));
                        d->setAuthStatus(format("HTTP %ld: %s", code, snip.c_str()));
                    } else {
                        d->setAuthStatus(format("Erro ao trocar ticket (HTTP %ld)", code));
                    }
                }
                break;
            } else if (op == "cancel") {
                d->setAuthStatus("Login cancelado no celular. Pressione A");
                break;
            }
        }
        ws.close();
        SDL_AtomicSet(&d->authDone, 1);
        return 0;
    }

    static std::string shortTime(const std::string& iso) {
        size_t t = iso.find('T');
        if (t != std::string::npos && t + 6 <= iso.size()) return iso.substr(t + 1, 5);
        return "";
    }

    static int apiRun(void* arg) {
        Discord* d = (Discord*)arg;
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1U << 1);
        SDL_LockMutex(d->mtx);
        ApiOp op = d->apiOp;
        std::string tok = d->apiToken, tid = d->apiTargetId, txt = d->apiText, replyTo = d->apiReply;
        SDL_UnlockMutex(d->mtx);

        std::string err, user;
        bool authOk = false;
        std::vector<DiscEntry> outG, outC;
        std::vector<DiscMsg> outM;
        std::string body;

        if (op == API_HOME) {
            long c1 = discordHttp("GET", "https://discord.com/api/v9/users/@me", tok, "", body, &d->apiCancel);
            if (c1 == 200) {
                const char* p = body.c_str();
                JVal u = jsonParse(p);
                const JVal* gn = u.get("global_name");
                const JVal* un = u.get("username");
                if (gn && !gn->str.empty() && gn->str != "null") user = gn->str;
                else if (un && !un->str.empty()) user = un->str;
                else user = "Discord";
                authOk = true;
            } else if (c1 == 401) {
                err = "Token inválido ou expirado";
            } else {
                err = format("Erro de conexão (HTTP %ld)", c1);
            }
            if (authOk) {
                outG.push_back({"@me", "Mensagens Diretas", "DMs", "", true});
                if (discordHttp("GET", "https://discord.com/api/v9/users/@me/guilds", tok, "", body, &d->apiCancel) == 200) {
                    const char* p = body.c_str();
                    JVal list = jsonParse(p);
                    for (const JVal& g : list.arr) {
                        const JVal* id = g.get("id");
                        const JVal* nm = g.get("name");
                        if (id && nm) outG.push_back({id->str, nm->str, "Servidor", "", false});
                    }
                }
                if (discordHttp("GET", "https://discord.com/api/v9/users/@me/channels", tok, "", body, &d->apiCancel) == 200) {
                    const char* p = body.c_str();
                    JVal list = jsonParse(p);
                    for (const JVal& ch : list.arr) {
                        const JVal* id = ch.get("id");
                        if (!id) continue;
                        std::string label;
                        const JVal* nm = ch.get("name");
                        if (nm && !nm->str.empty() && nm->str != "null") label = nm->str;
                        else {
                            const JVal* rec = ch.get("recipients");
                            if (rec) {
                                for (const JVal& r : rec->arr) {
                                    const JVal* rgn = r.get("global_name");
                                    const JVal* run = r.get("username");
                                    std::string rn = (rgn && !rgn->str.empty() && rgn->str != "null") ? rgn->str
                                                   : (run ? run->str : "");
                                    if (!rn.empty()) {
                                        if (!label.empty()) label += ", ";
                                        label += rn;
                                    }
                                }
                            }
                        }
                        if (label.empty()) label = "DM";
                        const JVal* lm = ch.get("last_message_id");
                        std::string lmid = (lm && lm->str != "null") ? lm->str : "";
                        outC.push_back({id->str, label, "DM", lmid, true});
                    }
                    std::sort(outC.begin(), outC.end(), [](const DiscEntry& a, const DiscEntry& b) {
                        if (a.lastMsgId.size() != b.lastMsgId.size()) return a.lastMsgId.size() > b.lastMsgId.size();
                        return a.lastMsgId > b.lastMsgId;
                    });
                }
            }
        } else if (op == API_CHANNELS) {
            if (tid == "@me") {
                if (discordHttp("GET", "https://discord.com/api/v9/users/@me/channels", tok, "", body, &d->apiCancel) == 200) {
                    const char* p = body.c_str();
                    JVal list = jsonParse(p);
                    for (const JVal& ch : list.arr) {
                        const JVal* id = ch.get("id");
                        if (!id) continue;
                        std::string label;
                        const JVal* nm = ch.get("name");
                        if (nm && !nm->str.empty() && nm->str != "null") label = nm->str;
                        else {
                            const JVal* rec = ch.get("recipients");
                            if (rec) {
                                for (const JVal& r : rec->arr) {
                                    const JVal* rgn = r.get("global_name");
                                    const JVal* run = r.get("username");
                                    std::string rn = (rgn && !rgn->str.empty() && rgn->str != "null") ? rgn->str
                                                   : (run ? run->str : "");
                                    if (!rn.empty()) { if (!label.empty()) label += ", "; label += rn; }
                                }
                            }
                        }
                        if (label.empty()) label = "DM";
                        const JVal* lm = ch.get("last_message_id");
                        std::string lmid = (lm && lm->str != "null") ? lm->str : "";
                        outC.push_back({id->str, label, "DM", lmid, true});
                    }
                    std::sort(outC.begin(), outC.end(), [](const DiscEntry& a, const DiscEntry& b) {
                        if (a.lastMsgId.size() != b.lastMsgId.size()) return a.lastMsgId.size() > b.lastMsgId.size();
                        return a.lastMsgId > b.lastMsgId;
                    });
                } else err = "Falha ao carregar DMs";
            } else {
                long code = discordHttp("GET", "https://discord.com/api/v9/guilds/" + tid + "/channels", tok, "", body, &d->apiCancel);
                if (code == 200) {
                    const char* p = body.c_str();
                    JVal list = jsonParse(p);
                    for (const JVal& ch : list.arr) {
                        const JVal* tp = ch.get("type");
                        const JVal* id = ch.get("id");
                        const JVal* nm = ch.get("name");
                        if (!id || !nm || !tp) continue;
                        if (tp->str == "0" || tp->str == "5")
                            outC.push_back({id->str, "# " + nm->str, "texto", "", false});
                    }
                } else err = format("Erro ao listar canais (%ld)", code);
            }
        } else if (op == API_MESSAGES || op == API_SEND) {
            if (op == API_SEND) {
                std::string payload = "{\"content\":\"" + jsonEscape(txt) + "\"";
                if (!replyTo.empty())
                    payload += ",\"message_reference\":{\"message_id\":\"" + jsonEscape(replyTo) + "\"}";
                payload += "}";
                long sc = discordHttp("POST", "https://discord.com/api/v9/channels/" + tid + "/messages", tok, payload, body, &d->apiCancel);
                if (sc != 200 && sc != 201) err = format("Falha ao enviar (HTTP %ld)", sc);
            }
            long mc = discordHttp("GET", "https://discord.com/api/v9/channels/" + tid + "/messages?limit=25", tok, "", body, &d->apiCancel);
            if (mc == 200) {
                const char* p = body.c_str();
                JVal list = jsonParse(p);
                for (int i = (int)list.arr.size() - 1; i >= 0; i--) {
                    const JVal& m = list.arr[i];
                    DiscMsg dm;
                    const JVal* mid = m.get("id");
                    if (mid) dm.id = mid->str;
                    const JVal* au = m.get("author");
                    if (au) {
                        const JVal* gn = au->get("global_name");
                        const JVal* un = au->get("username");
                        dm.author = (gn && !gn->str.empty() && gn->str != "null") ? gn->str
                                  : (un ? un->str : "Usuário");
                    }
                    const JVal* ts = m.get("timestamp");
                    if (ts) dm.time = shortTime(ts->str);
                    const JVal* ct = m.get("content");
                    dm.content = ct ? ct->str : "";
                    if (dm.content.empty()) {
                        const JVal* att = m.get("attachments");
                        if (att && !att->arr.empty()) dm.content = "[anexo]";
                        else dm.content = "[mídia/embed]";
                    }
                    outM.push_back(dm);
                }
            } else if (err.empty()) {
                err = format("Sem permissão ou erro ao ler chat (%ld)", mc);
            }
        }

        SDL_LockMutex(d->mtx);
        d->apiError = err;
        d->apiAuthOk = authOk;
        d->apiUser = user;
        d->apiGuilds.swap(outG);
        d->apiChannels.swap(outC);
        d->apiMsgs.swap(outM);
        SDL_UnlockMutex(d->mtx);
        SDL_AtomicSet(&d->apiDone, 1);
        return 0;
    }

    void startAuth() {
        if (!curlReady) { status = "Sem rede para iniciar o QR Code"; return; }
        stopAuth();
        SDL_AtomicSet(&authDone, 0);
        SDL_AtomicSet(&authCancel, 0);
        SDL_LockMutex(mtx);
        shQrDirty = false;
        shGotToken = false;
        shAuthOk = false;
        shStatus = "Iniciando login por QR Code...";
        SDL_UnlockMutex(mtx);
        hasQr = false;
        authRunning = true;
        authThread = SDL_CreateThreadWithStackSize(remoteAuthRun, "discord_ra", 512 * 1024, this);
        if (!authThread) {
            authRunning = false;
            status = "Sem memória para gerar o QR agora";
        }
    }

    void stopAuth() {
        if (authThread) {
            SDL_AtomicSet(&authCancel, 1);
            SDL_WaitThread(authThread, nullptr);
            authThread = nullptr;
        }
        authRunning = false;
    }

    void startApi(ApiOp op, const std::string& targetId = "", const std::string& text = "", const std::string& reply = "") {
        if (!curlReady || token.empty() || apiThread) return;
        SDL_AtomicSet(&apiDone, 0);
        SDL_AtomicSet(&apiCancel, 0);
        SDL_LockMutex(mtx);
        apiOp = op;
        apiToken = token;
        apiTargetId = targetId;
        apiText = text;
        apiReply = reply;
        SDL_UnlockMutex(mtx);
        clientBusy = true;
        apiThread = SDL_CreateThreadWithStackSize(apiRun, "discord_api", 512 * 1024, this);
        if (!apiThread) {
            clientBusy = false;
            status = "Sem memória para conectar agora";
        }
    }

    void loadAccounts() {
        accounts.clear();
        FILE* f = fopen(BASE_DIR "/discord_accounts.txt", "r");
        if (!f) return;
        char buf[640];
        while (accounts.size() < 8 && fgets(buf, sizeof(buf), f)) {
            std::string line(buf);
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
            size_t tab = line.find('\t');
            if (tab == std::string::npos) continue;
            accounts.push_back({line.substr(0, tab), sanitizeDiscordToken(line.substr(tab + 1))});
        }
        fclose(f);
    }
    void saveAccounts() {
        FILE* f = fopen(BASE_DIR "/discord_accounts.txt", "w");
        if (!f) return;
        for (auto& a : accounts) fprintf(f, "%s\t%s\n", a.name.c_str(), a.token.c_str());
        fclose(f);
    }
    void forgetToken(const std::string& t) {
        accounts.erase(std::remove_if(accounts.begin(), accounts.end(),
                       [&](const DiscAccount& a) { return a.token == t; }), accounts.end());
    }
    void rememberAccount() {
        if (token.empty()) return;
        forgetToken(token);
        accounts.insert(accounts.begin(), {username, token});
        if (accounts.size() > 8) accounts.resize(8);
        saveAccounts();
    }
    void signOut() {
        forgetToken(token);
        saveAccounts();
        disconnect();
    }

    void init(bool curlOk) {
        loadAccounts();
        curlReady = curlOk;
        mtx = SDL_CreateMutex();
        SDL_AtomicSet(&authDone, 0);
        SDL_AtomicSet(&authCancel, 0);
        SDL_AtomicSet(&apiDone, 0);
        SDL_AtomicSet(&apiCancel, 0);
        std::string cfg = readTrimmedFile(BASE_DIR "/discord_cfg.txt");
        if (cfg == "0") richPresence = false;
        token = sanitizeDiscordToken(readTrimmedFile(BASE_DIR "/discord_token.txt"));
        if (!token.empty()) {
            status = "Conectando à sua conta...";
            if (curlReady) startApi(API_HOME);
        }
    }

    void setToken(const std::string& newTok) {
        std::string clean = sanitizeDiscordToken(newTok);
        if (clean.empty()) {
            status = "Token vazio. Tente novamente.";
            return;
        }
        token = clean;
        stopAuth();
        writeTextFile(BASE_DIR "/discord_token.txt", token + "\n");
        connected = false;
        username.clear();
        status = "Validando conta no Discord...";
        if (curlReady) startApi(API_HOME);
    }

    void disconnect() {
        stopAuth();
        if (apiThread) {
            SDL_AtomicSet(&apiCancel, 1);
            SDL_WaitThread(apiThread, nullptr);
            apiThread = nullptr;
        }
        clientBusy = false;
        connected = false;
        hasQr = false;
        token.clear();
        username.clear();
        guilds.clear();
        channels.clear();
        messages.clear();
        activeGuildId.clear();
        activeChanId.clear();
        activeChanName = "Selecione um canal";
        guildSel = chanSel = chatScroll = col = 0;
        remove(BASE_DIR "/discord_token.txt");
        status = "Desconectado. Pressione A para novo QR";
    }

    void poll(bool uiOpen) {
        // Atualiza status/QR em tempo real enquanto auth roda
        if (authRunning) {
            std::string newUrl, newSt;
            bool dirty = false;
            SDL_LockMutex(mtx);
            newSt = shStatus;
            if (shQrDirty) { newUrl = shQrUrl; shQrDirty = false; dirty = true; }
            SDL_UnlockMutex(mtx);
            if (!newSt.empty()) status = newSt;
            if (dirty && !newUrl.empty()) {
                qrText = newUrl;
                hasQr = QrCode::encode(qrText, qr);
            }
            if (authThread && SDL_AtomicGet(&authDone)) {
                SDL_WaitThread(authThread, nullptr);
                authThread = nullptr;
                authRunning = false;
                bool gotTok = false;
                std::string tok;
                SDL_LockMutex(mtx);
                gotTok = shGotToken && shAuthOk;
                tok = shToken;
                status = shStatus;
                SDL_UnlockMutex(mtx);
                if (gotTok && !tok.empty()) setToken(tok);
            }
        }
        if (apiThread && SDL_AtomicGet(&apiDone)) {
            SDL_WaitThread(apiThread, nullptr);
            apiThread = nullptr;
            clientBusy = false;
            ApiOp op;
            std::string err, user;
            bool aok = false;
            std::vector<DiscEntry> og, oc;
            std::vector<DiscMsg> om;
            SDL_LockMutex(mtx);
            op = apiOp;
            err = apiError;
            user = apiUser;
            aok = apiAuthOk;
            og.swap(apiGuilds);
            oc.swap(apiChannels);
            om.swap(apiMsgs);
            SDL_UnlockMutex(mtx);
            if (op == API_HOME) {
                if (aok) {
                    connected = true;
                    username = user;
                    rememberAccount();
                    guilds.swap(og);
                    channels.swap(oc);
                    guildSel = 0;
                    chanSel = 0;
                    chatScroll = 0;
                    activeGuildId = "@me";
                    status = "Conectado como " + user;
                    if (!channels.empty()) {
                        activeChanId = channels[0].id;
                        activeChanName = channels[0].name;
                        startApi(API_MESSAGES, activeChanId);
                    }
                } else {
                    // Mantem discord_token.txt salvo em caso de erro de rede/HTTP; so apaga ao desconectar com '-'
                    connected = false;
                    status = err.empty() ? "Falha ao autenticar" : err;
                }
            } else if (op == API_CHANNELS) {
                if (err.empty()) {
                    channels.swap(oc);
                    chanSel = 0;
                    chatScroll = 0;
                    if (!channels.empty()) {
                        activeChanId = channels[0].id;
                        activeChanName = channels[0].name;
                        startApi(API_MESSAGES, activeChanId);
                    } else {
                        activeChanId.clear();
                        activeChanName = "Sem canais";
                        messages.clear();
                    }
                } else status = err;
            } else if (op == API_MESSAGES || op == API_SEND) {
                if (!om.empty() || err.empty()) messages.swap(om);
                if (!err.empty()) status = err;
                nextRefreshMs = SDL_GetTicks() + 5000;
            }
        }
        // Auto-atualizacao do chat aberto a cada 5s
        if (uiOpen && connected && !clientBusy && !activeChanId.empty() && SDL_GetTicks() >= nextRefreshMs) {
            nextRefreshMs = SDL_GetTicks() + 5000;
            startApi(API_MESSAGES, activeChanId);
        }
    }

    void shutdown() {
        stopAuth();
        if (apiThread) {
            SDL_AtomicSet(&apiCancel, 1);
            SDL_WaitThread(apiThread, nullptr);
            apiThread = nullptr;
        }
        if (mtx) { SDL_DestroyMutex(mtx); mtx = nullptr; }
    }
};
static Discord gDiscord;

// ============================================================================
//  Estado do aplicativo
// ============================================================================
enum Screen { SCR_PROFILES, SCR_HOME };
enum Focus { FOCUS_TOP, FOCUS_GAMES, FOCUS_BUTTONS, FOCUS_CARDS };
enum Action {
    ACT_NONE, ACT_CLOSE, ACT_BACK_SET, ACT_PLAY, ACT_SFX, ACT_MUSIC, ACT_CLEAR_CACHE, ACT_PROFILES, ACT_EXIT, ACT_SLEEP, ACT_SHUTDOWN,
    ACT_COVER, ACT_BACKGROUND, ACT_SRC_SGDB, ACT_SRC_LOCAL, ACT_RESTORE_ART, ACT_MOVE_TAB, ACT_MOVE_FIRST, ACT_RENAME,
    ACT_HIDE, ACT_UNHIDE_ALL, ACT_KEY, ACT_BRIGHTNESS, ACT_AUTOBRIGHT, ACT_VOLUME, ACT_MUSIC_VOL, ACT_TV_RES, ACT_VIBRATION, ACT_SLEEP_HH, ACT_SLEEP_TV,
    ACT_SYS_THEME, ACT_CONTROLLERS, ACT_NET, ACT_AIRPLANE, ACT_WIFI_MANUAL, ACT_WIFI_APPLET, ACT_BT_TOGGLE, ACT_BT_PROBE,
    ACT_MII, ACT_NEWUSER, ACT_USER_DETAIL, ACT_USER_USE, ACT_USER_NICK, ACT_USER_ICON,
    ACT_POWER, ACT_REBOOT, ACT_REBOOT_ASK, ACT_PAYLOAD, ACT_PAYLOAD_ASK, ACT_SHUTDOWN_ASK,
    ACT_THEME, ACT_COLOR, ACT_LOGO, ACT_DISCORD,
    ACT_SET_MAIN, ACT_SET_NET, ACT_SET_BT, ACT_SET_DATA, ACT_SET_DATA_APP, ACT_APP_DEL_ASK, ACT_APP_DEL_DO,
    ACT_SAVE_DEL_ASK1, ACT_SAVE_DEL_ASK2, ACT_SAVE_DEL_DO,
    ACT_SET_DISPLAY, ACT_SET_USERS, ACT_SET_SYS, ACT_SET_LAUNCHER,
    ACT_QHOME_ASK, ACT_QHOME_DO, ACT_APP_RESUME, ACT_APP_CLOSE, ACT_SESSION_AUDIO
};

enum SettingsPage {
    SET_NONE = 0, SET_MAIN, SET_NET, SET_BT, SET_DATA, SET_DATA_APP,
    SET_DISPLAY, SET_USERS, SET_USER_DETAIL, SET_SYS, SET_LAUNCHER
};

struct MenuItem {
    std::string label;
    Action action;
    int arg = 0;
    int slider = -1; // 0..100 quando for barra deslizante
};
struct Menu {
    bool open = false;
    bool full = false;
    SettingsPage page = SET_NONE;
    std::string title;
    std::vector<std::string> info;
    std::vector<MenuItem> items;
    int sel = 0;
    int targetIdx = -1; // indice de jogo/perfil em submenus
};

struct App {
    bool running = true;
    bool locked = false;
    bool grid = false;
    int lastGridPage = -1;
    float enter = 0, hx = 0, hy = 0;
    Screen screen = SCR_PROFILES;
    Focus focus = FOCUS_GAMES;
    int profileSel = 1;  // 0 = botao adicionar
    int activeProfile = 0;
    bool powerFocus = false;
    int tab = 0;
    int game = 0;        // posicao na aba atual
    int topSel = 0;      // 0 lupa, 1 engrenagem, 2 avatar
    int buttonSel = 0;   // 0 jogar, 1 "..."
    int cardSel = 0;
    float profileAnim = 1, gameAnim = 0, cardsAnim = 0;
    float fade = 1.0f;
    float selTime = 0;
    float parallax = 0;
    float bgT = 1.0f;
    SDL_Texture* bgCur = nullptr;
    SDL_Texture* bgPrev = nullptr;
    Menu menu;
    std::vector<std::string> album;   // capturas do console
    int albumPos = -1;
    SDL_Texture* albumTex = nullptr;
    bool artLogo = false;
    bool picker = false;              // escolha de capa / fundo
    std::vector<ArtChoice> art;
    int artSel = 0;
    bool artHero = false;
    std::vector<std::pair<std::string, std::string>> artGames;
    int artGameSel = 0;
    int artPage = 0;
    bool artEmpty = false;
    bool artOnline = false;
    std::string artTerm, artGameId;
    int artItem = -1;
    std::string toast;
    float toastTime = 0;
    float launchTime = 0;
    bool launchSent = false;
    float returnTime = 0;
    float settingsAnim = 0.0f;
    float settingsEnter = 0.0f;
    bool discordOpen = false;
    bool controllersOpen = false;
    int ctrlSel = 0;
    float rumbleTime = 0.0f;
    HidVibrationDeviceHandle rumbleHandles[6] = {};
    int rumbleCount = 0;
    std::string ctrlMsg;

    void showToast(const std::string& s) {
        toast = s;
        toastTime = 3.5f;
    }
};
static App app;

static const char* TAB_NAMES[4] = {"Recentes", "Jogos", "Mídia", "Homebrews"};

static Item* current() {
    if (app.game < 0 || app.game >= (int)gView.size()) return nullptr;
    return &gItems[gView[app.game]];
}

static void buildView(int tab) {
    buildFull(tab);
    if (app.grid) {
        if (tab >= 0) return;
        std::vector<int> all;
        for (int v : gView)
            if (gItems[v].kind == K_GAME) all.push_back(v);
        for (size_t i = 0; i < gItems.size(); i++)
            if (gItems[i].kind == K_GAME && !gItems[i].hidden && std::find(all.begin(), all.end(), (int)i) == all.end())
                all.push_back((int)i);
        gView.swap(all);
        return;
    }
    std::vector<int> out, folders;
    for (int v : gView) {
        if (gItems[v].kind == K_FOLDER) folders.push_back(v);
        else if (out.size() < 8) out.push_back(v);
    }
    if (!out.empty())
        for (size_t i = 0; i < gItems.size(); i++)
            if (gItems[i].kind == K_LIBRARY) out.push_back((int)i);
    out.insert(out.end(), folders.begin(), folders.end());
    gView.swap(out);
}

static void setTab(int tab) {
    app.grid = false;
    app.tab = tab;
    buildView(tab);
    app.game = 0;
    app.gameAnim = 0;
    app.selTime = 0;
    app.focus = FOCUS_GAMES;
    app.enter = 0;
}

// reconstroi a aba atual mantendo a selecao dentro dos limites
static void refreshView() {
    buildView(app.tab);
    app.game = std::max(0, std::min(app.game, (int)gView.size() - 1));
    app.gameAnim = (float)app.game;
    app.selTime = 0;
    if (gView.empty()) app.focus = FOCUS_GAMES;
}

static void openMenu(const std::string& title, const std::vector<std::string>& info, const std::vector<MenuItem>& items) {
    app.menu.open = true;
    app.menu.full = false;
    app.menu.page = SET_NONE;
    app.menu.title = title;
    app.menu.info = info;
    app.menu.items = items;
    app.menu.sel = 0;
}

static void openFullMenu(SettingsPage page, const std::string& title, const std::vector<std::string>& info, const std::vector<MenuItem>& items, int sel = 0) {
    app.menu.open = true;
    app.menu.full = true;
    app.menu.page = page;
    app.menu.title = title;
    app.menu.info = info;
    app.menu.items = items;
    app.menu.sel = std::max(0, std::min(sel, std::max(0, (int)items.size() - 1)));
    app.settingsAnim = 0.0f;
    app.settingsEnter = 0.0f;
}

static std::string formatBytes(s64 bytes) {
    if (bytes < 0) return "—";
    double b = (double)bytes;
    if (b >= 1024.0 * 1024.0 * 1024.0) return format("%.1f GB", b / (1024.0 * 1024.0 * 1024.0));
    if (b >= 1024.0 * 1024.0) return format("%.1f MB", b / (1024.0 * 1024.0));
    if (b >= 1024.0) return format("%.0f KB", b / 1024.0);
    return format("%lld B", (long long)bytes);
}

static std::string formatIp(u32 ip) {
    return format("%u.%u.%u.%u", ip & 0xFF, (ip >> 8) & 0xFF, (ip >> 16) & 0xFF, (ip >> 24) & 0xFF);
}

static s64 queryAppSize(u64 appId) {
    if (!gNsOk || appId == 0 || (appId >> 56) == 0xFF) return -1;
    NsApplicationOccupiedSize occ;
    std::memset(&occ, 0, sizeof(occ));
    if (R_FAILED(nsCalculateApplicationOccupiedSize(appId, &occ))) return -1;
    // Layout Horizon OS (0x80 bytes = 4 x 0x20: storageId + pad + app_size + patch_size + aoc_size)
    const u8* raw = (const u8*)&occ;
    s64 total = 0;
    const size_t nEnt = sizeof(occ) / 0x20;
    for (size_t i = 0; i < nEnt && i < 4; i++) {
        u64 a = 0, p = 0, c = 0;
        std::memcpy(&a, raw + i * 0x20 + 0x08, 8);
        std::memcpy(&p, raw + i * 0x20 + 0x10, 8);
        std::memcpy(&c, raw + i * 0x20 + 0x18, 8);
        total += (s64)(a + p + c);
    }
    return total;
}

static std::string queryFirmwareStr() {
    if (!gSetSysOk) return "Indisponível (serviço setsys)";
    SetSysFirmwareVersion fw;
    std::memset(&fw, 0, sizeof(fw));
    if (R_FAILED(setsysGetFirmwareVersion(&fw))) return "Erro ao ler firmware";
    return std::string(fw.display_version);
}

static std::string querySerialStr() {
    if (!gSetSysOk) return "Indisponível";
    SetSysSerialNumber sn;
    std::memset(&sn, 0, sizeof(sn));
    if (R_FAILED(setsysGetSerialNumber(&sn))) return "Bloqueado / erro";
    return sn.number[0] ? std::string(sn.number) : "Oculto (Exosphère/Incognito)";
}

static std::string queryAmsStr() {
    if (R_FAILED(splInitialize())) return "OFW / sem acesso ao SPL";
    u64 v = 0;
    std::string out = "OFW (sem Atmosphère)";
    if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &v))) {
        u32 ver = (u32)((v >> 16) & 0xFFFFFF);
        out = format("Atmosphère %u.%u.%u", (ver >> 16) & 0xFF, (ver >> 8) & 0xFF, ver & 0xFF);
    }
    splExit();
    return out;
}

static Service gAmsBpcSrv = {};

static Result amsBpcInitialize() {
    if (serviceIsActive(&gAmsBpcSrv)) return 0;
    return smGetService(&gAmsBpcSrv, "bpc:ams");
}

static void amsBpcExit() {
    serviceClose(&gAmsBpcSrv);
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
static Result amsBpcSetRebootPayload(const void* src, size_t size) {
    Result rc = serviceDispatch(&gAmsBpcSrv, 65001,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
        .buffers = { { src, size } },
    );
    if (R_FAILED(rc)) {
        rc = serviceDispatch(&gAmsBpcSrv, 0,
            .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
            .buffers = { { src, size } },
        );
    }
    return rc;
}
#pragma GCC diagnostic pop

static void renderPowerBanner(const std::string& title, const std::string& sub) {
    if (!gRen) return;
    SDL_SetRenderDrawColor(gRen, 8, 12, 20, 255);
    SDL_RenderClear(gRen);
    SDL_FRect card = {SCREEN_W * 0.5f - 320.0f, SCREEN_H * 0.5f - 78.0f, 640.0f, 156.0f};
    fillRounded(card, 20.0f, rgba(16, 22, 36, 245));
    strokeRounded(card, 20.0f, 1.5f, rgba(105, 165, 255, 175));
    drawText(title, SCREEN_W * 0.5f, SCREEN_H * 0.5f - 34.0f, 25, WHITE, 1, true, false);
    drawText(sub, SCREEN_W * 0.5f, SCREEN_H * 0.5f + 12.0f, 18, rgba(185, 202, 232, 220), 1, false, false);
    SDL_RenderPresent(gRen);
}

static void rebootToHekate() {
    const char* paths[2] = {
        "sdmc:/atmosphere/reboot_payload.bin",
        "sdmc:/bootloader/update.bin"
    };
    const size_t PAYLOAD_MAX = 0x24000;
    std::vector<u8> payload;
    bool loaded = false;

    for (const char* p : paths) {
        struct stat st;
        if (stat(p, &st) != 0 || st.st_size <= 0 || (size_t)st.st_size > PAYLOAD_MAX) continue;
        FILE* f = fopen(p, "rb");
        if (!f) continue;
        payload.assign(PAYLOAD_MAX, 0);
        size_t got = fread(payload.data(), 1, (size_t)st.st_size, f);
        fclose(f);
        if (got == (size_t)st.st_size) {
            loaded = true;
            break;
        }
    }

    // Garante flush e desmontagem segura do SD antes da troca de energia
    if (gBootFsMounted) {
        fsdevUnmountAll();
        gBootFsMounted = false;
    }

    Result spsmInitRc = spsmInitialize();
    if (loaded) {
        if (R_SUCCEEDED(amsBpcInitialize())) {
            amsBpcSetRebootPayload(payload.data(), payload.size());
            amsBpcExit();
        }
    }

    // Encerra HID e Applet antes de spsmShutdown para evitar travamento aguardando saída do app
    if (gBootWinOk && &__nx_win_exit) {
        __nx_win_exit();
        gBootWinOk = false;
    }
    if (gBootHidOk) {
        hidExit();
        gBootHidOk = false;
    }
    if (gBootAppletOk) {
        appletExit();
        gBootAppletOk = false;
    }

    Result rc = MAKERESULT(Module_Libnx, 1);
    if (R_SUCCEEDED(spsmInitRc)) {
        rc = spsmShutdown(true);
        spsmExit();
        if (R_SUCCEEDED(rc)) return;
    }

    if (R_SUCCEEDED(bpcInitialize())) {
        bpcRebootSystem();
        bpcExit();
    }
}

static void performPowerExit(PowerExitAction act) {
    if (act == PWR_REBOOT_HEKATE) {
        rebootToHekate();
        return;
    }
    if (act == PWR_SHUTDOWN) {
        if (gBootFsMounted) {
            fsdevUnmountAll();
            gBootFsMounted = false;
        }
        Result spsmInitRc = spsmInitialize();
        if (gBootWinOk && &__nx_win_exit) {
            __nx_win_exit();
            gBootWinOk = false;
        }
        if (gBootHidOk) {
            hidExit();
            gBootHidOk = false;
        }
        if (gBootAppletOk) {
            appletExit();
            gBootAppletOk = false;
        }
        Result rc = MAKERESULT(Module_Libnx, 1);
        if (R_SUCCEEDED(spsmInitRc)) {
            rc = spsmShutdown(false);
            spsmExit();
        }
        if (R_FAILED(rc) && R_SUCCEEDED(bpcInitialize())) {
            bpcShutdownSystem();
            bpcExit();
        }
    }
}

static void openPowerMenu() {
    openMenu("Energia", {}, {
        {"Modo de repouso", ACT_SLEEP},
        {"Reiniciar (Hekate)", ACT_PAYLOAD_ASK},
        {"Desligar o console", ACT_SHUTDOWN_ASK},
        {gIsQlaunch ? "Voltar ao HOME" : "Fechar o launcher", gIsQlaunch ? ACT_CLOSE : ACT_EXIT},
        {"Cancelar", ACT_CLOSE}
    });
}

static void clearRunningApp() {
    if (gHasRunningApp) {
        appletApplicationClose(&gRunningApp);
        std::memset(&gRunningApp, 0, sizeof(gRunningApp));
        gHasRunningApp = false;
        gGameInFront = false;
        gRunningAppId = 0;
        gRunningAppName.clear();
    }
}

static void openSettings(int sel = 0) {
    bool qHomeOn = !home::absent(home::live);
    openFullMenu(SET_MAIN, "Configurações", {}, {
        {gIsQlaunch ? "HOME ativo • recuperação pelo SD" :
             qHomeOn ? "HOME • verificar substituição no SD" : "HOME • testar como padrão",
             ACT_QHOME_ASK, qHomeOn ? 0 : 1},
        {"Rede e Internet", ACT_SET_NET},
        {"Bluetooth", ACT_SET_BT},
        {"Gerenciamento de Dados", ACT_SET_DATA},
        {"Controles e Sensores", ACT_CONTROLLERS},
        {"Tela e Som", ACT_SET_DISPLAY},
        {"Usuários e Miis", ACT_SET_USERS},
        {"Discord", ACT_DISCORD},
        {"Sistema e Energia", ACT_SET_SYS},
        {"Personalização do Launcher", ACT_SET_LAUNCHER},
        {"Voltar", ACT_CLOSE}
    }, sel);
}

static void openNetSettings(int sel = 0) {
    std::string connStr = "Status: Desconectado";
    std::string ipStr = "IP local: —";
    std::string ssidStr = "Rede atual: —";
    bool wirelessOn = true;

    if (gNifmOk) {
        bool wl = true;
        if (R_SUCCEEDED(nifmIsWirelessCommunicationEnabled(&wl))) wirelessOn = wl;
        NifmInternetConnectionType type;
        NifmInternetConnectionStatus st;
        u32 bars = 0;
        if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &bars, &st)) && st == NifmInternetConnectionStatus_Connected) {
            connStr = (type == NifmInternetConnectionType_WiFi)
                ? format("Status: Wi-Fi conectado (sinal %u/3)", bars)
                : "Status: Conectado por cabo (Ethernet)";
        }
        u32 ip = 0;
        if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip != 0)
            ipStr = "IP local: " + formatIp(ip);
        NifmNetworkProfileData prof;
        std::memset(&prof, 0, sizeof(prof));
        if (R_SUCCEEDED(nifmGetCurrentNetworkProfile(&prof))) {
            if (prof.wireless_setting_data.ssid[0])
                ssidStr = std::string("Rede atual: ") + std::string((const char*)prof.wireless_setting_data.ssid, strnlen((const char*)prof.wireless_setting_data.ssid, sizeof(prof.wireless_setting_data.ssid)));
            else if (prof.network_name[0])
                ssidStr = std::string("Rede atual: ") + std::string((const char*)prof.network_name, strnlen((const char*)prof.network_name, sizeof(prof.network_name)));
        }
    } else if (gSetSysOk) {
        setsysGetWirelessLanEnableFlag(&wirelessOn);
    }

    openFullMenu(SET_NET, "Rede e Internet", {
        connStr,
        ssidStr + "   |   " + ipStr,
        wirelessOn ? "Rádio Wi-Fi: Ligado (Modo Avião: OFF)" : "Rádio Wi-Fi: Desligado (Modo Avião: ON)"
    }, {
        {wirelessOn ? "Modo Avião: Desligado" : "Modo Avião: Ligado", ACT_AIRPLANE},
        {"Assistente Wi-Fi do sistema (Escanear redes)", ACT_WIFI_APPLET},
        {"Conectar Wi-Fi manual (SSID e senha)", ACT_WIFI_MANUAL},
        {"Atualizar status da rede", ACT_SET_NET},
        {"Voltar", ACT_BACK_SET}
    }, sel);
}

static void openBtSettings(int sel = 0) {
    bool btOn = true;
    std::string flagInfo = "Bluetooth: status indisponível";
    if (gSetSysOk && R_SUCCEEDED(setsysGetBluetoothEnableFlag(&btOn)))
        flagInfo = btOn ? "Bluetooth do sistema: Ativado" : "Bluetooth do sistema: Desativado";
    openFullMenu(SET_BT, "Bluetooth", {
        flagInfo,
        "Pareamento de áudio Bluetooth exige privilégio btm:sys (qlaunch)."
    }, {
        {btOn ? "Desativar Bluetooth" : "Ativar Bluetooth", ACT_BT_TOGGLE},
        {"Verificar serviços Bluetooth (btm / btdrv)", ACT_BT_PROBE},
        {"Abrir gerenciamento de Controles sem fio", ACT_CONTROLLERS},
        {"Voltar", ACT_BACK_SET}
    }, sel);
}

static void openDataSettings(int sel = 0) {
    s64 nandFree = -1, nandTot = -1, sdFree = -1, sdTot = -1;
    if (gNsOk) {
        nsGetFreeSpaceSize(NcmStorageId_BuiltInUser, &nandFree);
        nsGetTotalSpaceSize(NcmStorageId_BuiltInUser, &nandTot);
        nsGetFreeSpaceSize(NcmStorageId_SdCard, &sdFree);
        nsGetTotalSpaceSize(NcmStorageId_SdCard, &sdTot);
    }
    if (sdTot <= 0) {
        struct statvfs st;
        if (statvfs("sdmc:/", &st) == 0) {
            sdTot = (s64)st.f_blocks * (s64)st.f_frsize;
            sdFree = (s64)st.f_bavail * (s64)st.f_frsize;
        }
    }
    std::vector<MenuItem> items;
    for (size_t i = 0; i < gItems.size(); i++) {
        if (gItems[i].kind != K_GAME) continue;
        s64 sz = queryAppSize(gItems[i].id);
        std::string lbl = ellipsize(gItems[i].name, 20, false, 520);
        if (sz >= 0) lbl += "  (" + formatBytes(sz) + ")";
        items.push_back({lbl, ACT_SET_DATA_APP, (int)i});
    }
    items.push_back({"Limpar cache de wallpapers do launcher", ACT_CLEAR_CACHE});
    items.push_back({"Voltar", ACT_BACK_SET});

    openFullMenu(SET_DATA, "Gerenciamento de Dados", {
        "NAND: " + formatBytes(nandFree) + " livres de " + formatBytes(nandTot),
        "Cartão SD: " + formatBytes(sdFree) + " livres de " + formatBytes(sdTot)
    }, items, sel);
}

static void openDataAppSettings(int idx) {
    if (idx < 0 || idx >= (int)gItems.size()) { openDataSettings(); return; }
    const Item& it = gItems[idx];
    s64 sz = queryAppSize(it.id);
    app.menu.targetIdx = idx;
    openFullMenu(SET_DATA_APP, ellipsize(it.name, 24, true, 760), {
        format("Title ID: %016llX   |   Tamanho: %s", (unsigned long long)it.id, formatBytes(sz).c_str()),
        "Atenção: apagar software ou saves é irreversível."
    }, {
        {"Desinstalar / Apagar software", ACT_APP_DEL_ASK, idx},
        {"Apagar dados salvos (Saves)", ACT_SAVE_DEL_ASK1, idx},
        {"Voltar", ACT_SET_DATA}
    }, 0);
}

static void openDisplaySettings(int sel = 0) {
    int brightPct = 50;
    bool autoB = false;
    if (gLblOk) {
        float b = 0.5f;
        if (R_SUCCEEDED(lblGetCurrentBrightnessSetting(&b))) brightPct = (int)(clampf(b, 0.0f, 1.0f) * 100.0f + 0.5f);
        lblIsAutoBrightnessControlEnabled(&autoB);
    }
    int vibPct = 100;
    const char* hhPlans[6] = {"1 min", "3 min", "5 min", "10 min", "30 min", "Nunca"};
    const char* tvPlans[6] = {"1 hora", "2 horas", "3 horas", "6 horas", "12 horas", "Nunca"};
    int hhIdx = 2, tvIdx = 0;
    const char* tvResNames[4] = {"Automático", "1080p", "720p", "480p"};
    int tvResIdx = 0;
    ColorSetId sysTheme = ColorSetId_Dark;
    if (gSetSysOk) {
        float vv = 1.0f;
        if (R_SUCCEEDED(setsysGetVibrationMasterVolume(&vv))) vibPct = (int)(clampf(vv, 0.0f, 1.0f) * 100.0f + 0.5f);
        SetSysSleepSettings sl;
        std::memset(&sl, 0, sizeof(sl));
        if (R_SUCCEEDED(setsysGetSleepSettings(&sl))) {
            hhIdx = std::max(0, std::min(5, (int)sl.handheld_sleep_plan));
            tvIdx = std::max(0, std::min(5, (int)sl.console_sleep_plan));
        }
        SetSysTvSettings tvs;
        std::memset(&tvs, 0, sizeof(tvs));
        if (R_SUCCEEDED(setsysGetTvSettings(&tvs))) {
            tvResIdx = std::max(0, std::min(3, (int)tvs.tv_resolution));
        }
        setsysGetColorSetId(&sysTheme);
    }

    std::vector<MenuItem> items = {
        {format("Brilho da tela: %d%%", brightPct), ACT_BRIGHTNESS, 0, brightPct},
        {autoB ? "Brilho automático: Ligado" : "Brilho automático: Desligado", ACT_AUTOBRIGHT},
        {format("Volume do launcher: %d%%", gAudio.volumePct), ACT_VOLUME, 0, gAudio.volumePct},
        {gAudio.sfxOn ? "Efeitos sonoros: Ligados" : "Efeitos sonoros: Desligados", ACT_SFX},
        {gAudio.musicOn ? "Música ambiente: Ligada" : "Música ambiente: Desligada", ACT_MUSIC},
        {format("Volume da música: %d%%", gAudio.musicVolPct), ACT_MUSIC_VOL, 0, gAudio.musicVolPct},
        {std::string("Resolução da TV (Modo Dock): ") + tvResNames[tvResIdx], ACT_TV_RES},
        {format("Vibração dos controles: %d%%", vibPct), ACT_VIBRATION, 0, vibPct},
        {std::string("Suspensão (Portátil): ") + hhPlans[hhIdx], ACT_SLEEP_HH},
        {std::string("Suspensão (TV): ") + tvPlans[tvIdx], ACT_SLEEP_TV},
        {sysTheme == ColorSetId_Light ? "Tema do sistema (Switch): Claro" : "Tema do sistema (Switch): Escuro", ACT_SYS_THEME},
        {"Voltar", ACT_BACK_SET}
    };
    bool paused = gIsQlaunch && !gAudio.ok;
    if (paused) items.insert(items.begin()+2, MenuItem{"Ativar áudio nesta sessão", ACT_SESSION_AUDIO});
    openFullMenu(SET_DISPLAY, "Tela e Som", {
        paused ? "Áudio do launcher pausado. As preferências estão salvas." :
                 "Use ← / → nas barras para ajustar brilho, volume, música e vibração."
    }, items, sel);
}

static void openUsersSettings(int sel = 0) {
    std::vector<MenuItem> items;
    for (size_t i = 0; i < gProfiles.size(); i++) {
        std::string lbl = gProfiles[i].name;
        if ((int)i == app.activeProfile) lbl += "  (Ativo)";
        items.push_back({lbl, ACT_USER_DETAIL, (int)i});
    }
    items.push_back({"Criar novo usuário", ACT_NEWUSER});
    items.push_back({"Editar Miis", ACT_MII});
    items.push_back({"Ir para tela de seleção de perfis", ACT_PROFILES});
    items.push_back({"Voltar", ACT_BACK_SET});
    openFullMenu(SET_USERS, "Usuários e Miis", {
        format("Perfis encontrados no console: %d", (int)gProfiles.size())
    }, items, sel);
}

static void openUserDetail(int idx) {
    if (idx < 0 || idx >= (int)gProfiles.size()) { openUsersSettings(); return; }
    app.menu.targetIdx = idx;
    openFullMenu(SET_USER_DETAIL, gProfiles[idx].name, {
        idx == app.activeProfile ? "Este é o perfil ativo no launcher." : "Perfil disponível neste console."
    }, {
        {"Usar este perfil agora", ACT_USER_USE, idx},
        {"Editar apelido do usuário", ACT_USER_NICK, idx},
        {"Editar avatar do usuário", ACT_USER_ICON, idx},
        {"Voltar", ACT_SET_USERS}
    }, 0);
}

static void openSysSettings(int sel = 0) {
    std::string payloadFound = (access("sdmc:/atmosphere/reboot_payload.bin", F_OK) == 0 ||
                                access("sdmc:/bootloader/update.bin", F_OK) == 0)
        ? "Payload encontrado no SD (reboot_payload.bin / Hekate)"
        : "Nenhum payload extra encontrado (reboot padrão)";
    openFullMenu(SET_SYS, "Sistema e Energia", {
        "Firmware: " + queryFirmwareStr() + "   |   " + queryAmsStr(),
        "Série: " + querySerialStr(),
        payloadFound
    }, {
        {"Modo de repouso", ACT_SLEEP},
        {"Reiniciar (Hekate)", ACT_PAYLOAD_ASK},
        {"Desligar o console", ACT_SHUTDOWN_ASK},
        {"Voltar", ACT_BACK_SET}
    }, sel);
}

static void openLauncherSettings(int sel = 0) {
    const char* tNames[3] = {"PS5", "PS4", "Moderno"};
    std::vector<MenuItem> items = {
        {std::string("Tema do launcher: ") + tNames[gTheme % 3], ACT_THEME},
        {sgdbKey().empty() ? "Chave do SteamGridDB: não definida" : "Chave do SteamGridDB: definida", ACT_KEY},
        {"Mostrar itens ocultos", ACT_UNHIDE_ALL},
        {"Limpar cache de wallpapers", ACT_CLEAR_CACHE},
        {gIsQlaunch ? "Voltar ao HOME" : "Fechar o launcher", gIsQlaunch ? ACT_CLOSE : ACT_EXIT},
        {"Voltar", ACT_BACK_SET}
    };
    if (gTheme == 1) {
        const char* n[3] = {"Cor do fundo PS4: Azul", "Cor do fundo PS4: Vermelho", "Cor do fundo PS4: Roxo"};
        items.insert(items.begin() + 1, {n[gColor], ACT_COLOR});
    }
    openFullMenu(SET_LAUNCHER, "Personalização do Launcher", {}, items, sel);
}

static void openOptions() {
    Item* g = current();
    if (!g || g->kind >= K_FOLDER) return;
    std::vector<MenuItem> m = {{g->kind == K_GAME ? "Jogar" : "Abrir", ACT_PLAY},
                               {"Trocar capa", ACT_COVER},
                               {"Escolher logo", ACT_LOGO},
                               {"Trocar fundo", ACT_BACKGROUND},
                               {"Restaurar imagens originais", ACT_RESTORE_ART}};
    for (int t = 0; t < 3; t++)
        if (t != g->tab) m.push_back({std::string("Mover para ") + TAB_NAMES[t + 1], ACT_MOVE_TAB, t});
    m.push_back({"Mover para o início", ACT_MOVE_FIRST});
    m.push_back({"Renomear", ACT_RENAME});
    m.push_back({"Ocultar", ACT_HIDE});
    openMenu(ellipsize(g->name, 30, true, 520), {}, m);
}

static bool keyboard(const char* guide, std::string& text, int maxLen) {
    SwkbdConfig kbd;
    char out[512] = {0};
    if (maxLen > (int)sizeof(out) - 1) maxLen = (int)sizeof(out) - 1;
    if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetGuideText(&kbd, guide);
    swkbdConfigSetInitialText(&kbd, text.c_str());
    swkbdConfigSetStringLenMax(&kbd, maxLen);
    Result rc = swkbdShow(&kbd, out, sizeof(out));
    swkbdClose(&kbd);
    if (R_FAILED(rc) || !out[0]) return false;
    text = out;
    return true;
}

static void openAlbum() {
    app.album.clear();
    std::vector<std::pair<std::string, int>> dirs = {{"sdmc:/Nintendo/Album", 0}};
    while (!dirs.empty()) {
        auto cur = dirs.back();
        dirs.pop_back();
        DIR* d = opendir(cur.first.c_str());
        if (!d) continue;
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            std::string p = cur.first + "/" + e->d_name;
            size_t n = strlen(e->d_name);
            bool isDir = e->d_type == DT_DIR;
            if (e->d_type == DT_UNKNOWN) {
                struct stat st;
                isDir = stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
            }
            if (n > 4 && strcasecmp(e->d_name + n - 4, ".jpg") == 0) app.album.push_back(p);
            else if (cur.second < 4 && isDir) dirs.push_back({p, cur.second + 1});
        }
        closedir(d);
    }
    // nomes comecam com data e hora: mais recentes primeiro
    std::sort(app.album.begin(), app.album.end(), [](const std::string& a, const std::string& b) {
        size_t pa = a.rfind('/'), pb = b.rfind('/');
        return (pa == std::string::npos ? a : a.substr(pa)) > (pb == std::string::npos ? b : b.substr(pb));
    });
    if (app.album.empty()) app.showToast("Nenhuma captura encontrada no cartão SD");
    else app.albumPos = 0;
}

static void showAlbum(int pos) {
    if (app.albumTex) SDL_DestroyTexture(app.albumTex);
    app.albumTex = nullptr;
    app.albumPos = pos;
    if (pos < 0) return;
    SDL_Surface* s = IMG_Load(app.album[pos].c_str());
    app.albumTex = textureFromSurface(s);
    if (s) SDL_FreeSurface(s);
}

static void setGrid(bool on) {
    app.grid = on;
    app.lastGridPage = -1;
    buildView(app.tab);
    app.game = 0;
    app.gameAnim = 0;
    app.hx = 0;
    app.hy = 0;
    app.selTime = 0;
    app.enter = 0;
    app.focus = FOCUS_GAMES;
}

// Cria os saves que faltam, como o HOME oficial faz antes de abrir um jogo.
static void ensureSaveData(u64 appId, u64 owner, AccountUid uid, FsSaveDataType type,
                           FsSaveDataSpaceId space, u64 size, u64 journal) {
    if (size == 0) return;
    FsSaveDataAttribute attr = {};
    attr.application_id = appId;
    attr.uid = uid;
    attr.save_data_type = type;
    attr.save_data_rank = FsSaveDataRank_Primary;
    FsFileSystem fs;
    if (R_SUCCEEDED(fsOpenSaveDataFileSystem(&fs, space, &attr))) {
        fsFsClose(&fs);
        return;
    }
    FsSaveDataCreationInfo info = {};
    info.save_data_size = (s64)size;
    info.journal_size = (s64)journal;
    info.available_size = 0x4000;
    info.owner_id = type == FsSaveDataType_Bcat ? 0x010000000000000CULL : owner;
    info.save_data_space_id = (u8)space;
    FsSaveDataMetaInfo meta = {};
    meta.size = type == FsSaveDataType_Bcat ? 0 : 0x40060;
    meta.type = type == FsSaveDataType_Bcat ? FsSaveDataMetaType_None : FsSaveDataMetaType_Thumbnail;
    Result rc = fsCreateSaveDataFileSystem(&attr, &info, &meta);
    if (R_FAILED(rc)) traceResult("create save", rc);
}

static void ensureAllSaveData(u64 appId, AccountUid uid) {
    if (!gNsOk) return;
    NsApplicationControlData* ctl = (NsApplicationControlData*)std::malloc(sizeof(NsApplicationControlData));
    if (!ctl) return;
    u64 size = 0;
    if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, appId, ctl, sizeof(*ctl), &size)) &&
        size >= sizeof(ctl->nacp)) {
        const NacpStruct& n = ctl->nacp;
        const AccountUid none = {};
        if (accountUidIsValid(&uid))
            ensureSaveData(appId, n.save_data_owner_id, uid, FsSaveDataType_Account, FsSaveDataSpaceId_User,
                           n.user_account_save_data_size, n.user_account_save_data_journal_size);
        ensureSaveData(appId, n.save_data_owner_id, none, FsSaveDataType_Device, FsSaveDataSpaceId_User,
                       n.device_save_data_size, n.device_save_data_journal_size);
        ensureSaveData(appId, n.save_data_owner_id, none, FsSaveDataType_Temporary, FsSaveDataSpaceId_Temporary,
                       n.temporary_storage_size, 0);
        ensureSaveData(appId, n.save_data_owner_id, none, FsSaveDataType_Cache, FsSaveDataSpaceId_User,
                       n.cache_storage_size, n.cache_storage_journal_size);
        ensureSaveData(appId, n.save_data_owner_id, none, FsSaveDataType_Bcat, FsSaveDataSpaceId_User,
                       n.bcat_delivery_cache_storage_size, 0x200000);
    }
    std::free(ctl);
}

// Informa ao jogo qual usuario foi escolhido (senao muitos jogos nao abrem).
static Result pushSelectedUser(AccountUid uid) {
    struct { u32 magic; u8 selected; u8 pad[3]; AccountUid uid; u8 unused[0x70]; } arg = {};
    static_assert(sizeof(arg) == 0x88, "PreselectedUser");
    arg.magic = 0xC79497CA;
    arg.selected = 1;
    arg.uid = uid;
    AppletStorage st;
    Result rc = appletCreateStorage(&st, sizeof(arg));
    if (R_FAILED(rc)) return rc;
    rc = appletStorageWrite(&st, 0, &arg, sizeof(arg));
    if (R_FAILED(rc)) {
        appletStorageClose(&st);
        return rc;
    }
    // o push assume o storage e o fecha
    return appletApplicationPushLaunchParameter(&gRunningApp, AppletLaunchParameterKind_PreselectedUser, &st);
}

static void discardPreparedApp() {
    if (!gLaunchPrepared) return;
    appletApplicationClose(&gRunningApp);
    std::memset(&gRunningApp, 0, sizeof(gRunningApp));
    gLaunchPrepared = false;
}

static Result prepareApp(u64 appId) {
    clearRunningApp();
    discardPreparedApp();
    AccountUid uid = {};
    if (app.activeProfile >= 0 && app.activeProfile < (int)gProfiles.size())
        uid = gProfiles[app.activeProfile].uid;
    nsTouchApplication(appId);
    ensureAllSaveData(appId, uid);
    Result rc = appletCreateApplication(&gRunningApp, appId);
    if (R_FAILED(rc)) return rc;
    gLaunchPrepared = true;
    if (accountUidIsValid(&uid)) {
        Result user = pushSelectedUser(uid);
        if (R_FAILED(user)) traceResult("preselected user", user);
    }
    return 0;
}

// Credenciais e threads so sao carregadas quando o usuario abre o Discord.
static void openDiscord() {
    if (!gDiscord.mtx) gDiscord.init(gWalls.netReady);
    else gDiscord.curlReady = gWalls.netReady;
    gDiscord.accountsOpen = false;
    app.discordOpen = true;
}

static void launchGame() {
    Item* g = current();
    if (!g || app.launchTime > 0) return;
    gAudio.play(SFX_SELECT);
    if (g->kind == K_LIBRARY) {
        setGrid(true);
    } else if (g->kind == K_FOLDER) {
        app.grid = false;
        setTab(g->order);
    } else if (g->kind == K_ALBUM) {
        openAlbum();
        if (app.albumPos == 0) showAlbum(0);
    } else if (g->kind == K_MUSIC) {
        if (gIsQlaunch && !gAudio.ok) {
            app.showToast("Ative o áudio em Tela e Som");
            return;
        }
        gAudio.setMusic(!gAudio.musicOn);
        app.showToast(gAudio.musicOn ? "Música ligada" : "Música desligada");
    } else if (g->kind == K_BREW) {
        if (gIsQlaunch) {
            app.showToast("Homebrews exigem o hbmenu no modo qlaunch");
            return;
        }
        std::string args = "\"" + g->path + "\"";
        if (envHasNextLoad() && R_SUCCEEDED(envSetNextLoad(g->path.c_str(), args.c_str()))) app.running = false;
        else app.showToast("Este modo não permite abrir homebrews");
    } else {
        if (gIsQlaunch && gHasRunningApp) {
            app.showToast("Encerre o jogo atual antes de abrir outro.");
            return;
        }
        app.launchTime = 0.001f;
        app.launchSent = false;
    }
}

static void clearCache() {
    DIR* d = opendir(CACHE_DIR);
    if (d) {
        std::vector<std::string> files;
        while (dirent* e = readdir(d))
            if (strstr(e->d_name, "_bg.")) files.push_back(std::string(CACHE_DIR "/") + e->d_name);
        closedir(d);
        for (auto& f : files) remove(f.c_str());
    }
    gWalls.clearMemory(app.bgCur, app.bgPrev);
    app.bgT = 1.0f;
}

static void clampActiveProfile() {
    if (gProfiles.empty()) app.activeProfile = 0;
    else if (app.activeProfile < 0 || app.activeProfile >= (int)gProfiles.size()) app.activeProfile = 0;
    int maxSel = (int)gProfiles.size();
    if (app.profileSel < 0) app.profileSel = 0;
    else if (app.profileSel > maxSel) app.profileSel = maxSel;
}

static void goProfiles() {
    clampActiveProfile();
    app.screen = SCR_PROFILES;
    app.grid = false;
    app.powerFocus = false;
    app.profileSel = app.activeProfile + 1;
    app.fade = 1.0f;
}

static void selectGame(int idx) {
    if (idx < 0 || idx >= (int)gView.size() || idx == app.game) return;
    app.parallax = idx > app.game ? 36.0f : -36.0f;
    app.game = idx;
    app.selTime = 0;
    gAudio.play(SFX_MOVE);
}

static void searchGame() {
    std::string q;
    if (!keyboard("Nome do jogo ou homebrew", q, 60)) return;
    q = utf8Lower(q);
    for (int t = 0; t < 3; t++) {
        app.grid = true;
        buildView(t);
        for (size_t i = 0; i < gView.size(); i++)
            if (utf8Lower(gItems[gView[i]].name).find(q) != std::string::npos) {
                setTab(t);
                if (i >= 8) { app.grid = true; buildView(t); }
                app.game = (int)i;
                app.gameAnim = (float)i;
                app.lastGridPage = (int)i / 18;
                app.hx = (float)((int)i % 18 % 6);
                app.hy = (float)((int)i % 18 / 6);
                return;
            }
    }
    app.grid = false;
    refreshView();
    app.showToast("Nada encontrado");
}

static std::string mediaDir(const Item& it) {
    std::string d = std::string(MEDIA_DIR "/") + titleHex(it.id);
    mkdir(d.c_str(), 0777);
    return d;
}

static void removeBackgrounds(const std::string& dir) {
    removeMediaFiles(dir, "bg");
}

static void freeArt() {
    for (auto& a : app.art) {
        if (a.surf) SDL_FreeSurface(a.surf);
        if (a.tex) SDL_DestroyTexture(a.tex);
    }
    app.art.clear();
}

// Baixa a pagina atual do tipo atual; sem jogo escolhido, procura pelo nome.
static void fetchArt() {
    std::string key = sgdbKey();
    if (!gWalls.netReady) { app.showToast("Rede indisponível"); return; }
    if (key.empty()) { app.showToast("Defina a chave do SteamGridDB nas Configurações"); return; }
    freeArt();
    app.picker = true;
    app.artOnline = true;
    app.artEmpty = false;
    app.artSel = 0;
    gJob.apply = false;
    gJob.hero = app.artHero;
    gJob.logo = app.artLogo;
    gJob.key = key;
    gJob.term = app.artTerm;
    gJob.gameId = app.artGameId;
    gJob.page = app.artPage;
    gJob.start();
}

static void searchArt(const std::string& term) {
    app.artTerm.clear();
    // remove simbolos de marca, que atrapalham a busca
    for (size_t i = 0; i < term.size(); i++) {
        if (term.compare(i, 3, "\xE2\x84\xA2") == 0) { i += 2; continue; }
        if (term.compare(i, 2, "\xC2\xAE") == 0 || term.compare(i, 2, "\xC2\xA9") == 0) { i += 1; continue; }
        app.artTerm += term[i];
    }
    app.artGameId.clear();
    app.artGames.clear();
    app.artGameSel = 0;
    app.artPage = 0;
    fetchArt();
}

static void localArt() {
    const std::string dir = BASE_DIR "/my-pictures";
    freeArt();
    app.artOnline = false;
    app.artEmpty = false;
    app.artGames.clear();
    app.artGameId.clear();
    DIR* d = opendir(dir.c_str());
    if (d) {
        while (dirent* e = readdir(d)) {
            const char* ext = strrchr(e->d_name, '.');
            if (!ext || (strcasecmp(ext, ".png") && strcasecmp(ext, ".jpg") && strcasecmp(ext, ".jpeg"))) continue;
            if (app.art.size() >= 40) break;
            ArtChoice a;
            a.source = dir + "/" + e->d_name;
            a.surf = shrink(IMG_Load(a.source.c_str()), 420);
            if (a.surf) app.art.push_back(a);
        }
        closedir(d);
    }
    if (app.art.empty()) { app.showToast("Coloque imagens em ps5-launcher/my-pictures"); return; }
    app.picker = true;
    app.artSel = 0;
}

static void applyArt() {
    if (app.artItem < 0 || app.artItem >= (int)gItems.size() || app.artSel < 0 || app.artSel >= (int)app.art.size()) return;
    Item& it = gItems[app.artItem];
    std::string dir = mediaDir(it);
    gJob.apply = true;
    gJob.hero = app.artHero;
    gJob.logo = app.artLogo;
    gJob.source = app.art[app.artSel].source;
    // grava em arquivo temporario; so substitui o antigo se der certo
    gJob.dest = dir + "/new.tmp";
    freeArt();
    gJob.start();
}

// Logos: decodificados em uma thread separada para nao travar a navegacao
struct Logos {
    static const size_t MAX = 12;
    struct Entry { SDL_Texture* tex; u32 used; };
    ImageWorker thread;
    SDL_mutex* mtx = nullptr;
    SDL_cond* cond = nullptr;
    // protegidos por mtx
    bool quit = false;
    u64 wanted = 0, done = 0, busy = 0;
    bool hasDone = false;
    SDL_Surface* surf = nullptr;
    u32 doneGen = 0;
    std::map<u64, u32> itemGen;
    // somente thread principal
    std::map<u64, Entry> cache;
    std::unordered_map<SDL_Texture*, std::pair<int, int>> dims;

    u32 genOf(u64 id) const {
        auto it = itemGen.find(id);
        return it == itemGen.end() ? 0 : it->second;
    }

    static int run(void* arg) {
        Logos* l = (Logos*)arg;
        if (!gIsQlaunch) svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1U << 1);  // fora do nucleo da interface
        SDL_LockMutex(l->mtx);
        while (true) {
            while (!l->quit && (!l->wanted || l->hasDone)) SDL_CondWait(l->cond, l->mtx);
            if (l->quit) break;
            u64 id = l->wanted;
            u32 g = l->genOf(id);
            l->wanted = 0;
            l->busy = id;
            SDL_UnlockMutex(l->mtx);
            std::string p = findMediaFile(std::string(MEDIA_DIR "/") + titleHex(id), "logo");
            SDL_Surface* s = !p.empty() ? shrink(IMG_Load(p.c_str()), 420) : nullptr;
            SDL_LockMutex(l->mtx);
            l->busy = 0;
            l->done = id;
            l->doneGen = g;
            l->surf = s;
            l->hasDone = true;
        }
        SDL_UnlockMutex(l->mtx);
        return 0;
    }

    void init() {
        mtx = SDL_CreateMutex();
        cond = SDL_CreateCond();
        if (!mtx || !cond) return;
        thread.start(gIsQlaunch, run, "logos", 256 * 1024, this);
    }

    // true = ja sabemos a resposta (tex pode ser nulo se o jogo nao tem logo)
    bool get(u64 id, SDL_Texture*& tex) {
        tex = nullptr;
        auto it = cache.find(id);
        if (it == cache.end()) return false;
        it->second.used = gFrame;
        tex = it->second.tex;
        return true;
    }

    bool getDims(SDL_Texture* tex, int& w, int& h) const {
        auto it = dims.find(tex);
        if (it == dims.end()) return false;
        w = it->second.first;
        h = it->second.second;
        return true;
    }

    void request(u64 id) {
        if (!gAllowHomeArtwork || !thread || cache.count(id)) return;
        SDL_LockMutex(mtx);
        if (busy != id && !(hasDone && done == id)) {
            wanted = id;
            SDL_CondSignal(cond);
        }
        SDL_UnlockMutex(mtx);
    }

    void poll() {
        if (!thread) return;
        SDL_LockMutex(mtx);
        bool got = hasDone;
        u64 id = done;
        SDL_Surface* s = surf;
        bool stale = got && doneGen != genOf(id);
        hasDone = false;
        surf = nullptr;
        SDL_CondSignal(cond);
        SDL_UnlockMutex(mtx);
        if (!got) return;
        if (!stale && !cache.count(id)) {
            if (cache.size() >= (gIsQlaunch ? 6u : MAX)) {  // descarta o usado ha mais tempo
                auto old = cache.begin();
                for (auto i = cache.begin(); i != cache.end(); ++i)
                    if (i->second.used < old->second.used) old = i;
                if (old->second.tex) {
                    dims.erase(old->second.tex);
                    SDL_DestroyTexture(old->second.tex);
                }
                cache.erase(old);
            }
            int sw = s ? s->w : 0, sh = s ? s->h : 0;
            SDL_Texture* tex = textureFromSurface(s);
            if (tex) dims[tex] = {sw, sh};
            cache[id] = {tex, gFrame};
        }
        if (s) SDL_FreeSurface(s);
    }

    void drop(u64 id) {
        if (mtx) {
            SDL_LockMutex(mtx);
            itemGen[id]++;  // invalida apenas leituras deste jogo
            SDL_UnlockMutex(mtx);
        }
        auto it = cache.find(id);
        if (it == cache.end()) return;
        if (it->second.tex) {
            dims.erase(it->second.tex);
            SDL_DestroyTexture(it->second.tex);
        }
        cache.erase(it);
    }

    void shutdown() {
        if (thread) {
            SDL_LockMutex(mtx);
            quit = true;
            SDL_CondSignal(cond);
            SDL_UnlockMutex(mtx);
            thread.join();
        }
        if (surf) SDL_FreeSurface(surf);
        for (auto& e : cache)
            if (e.second.tex) SDL_DestroyTexture(e.second.tex);
        if (cond) SDL_DestroyCond(cond);
        if (mtx) SDL_DestroyMutex(mtx);
    }
};
static Logos gLogos;

static void pollJob() {
    if (!gJob.finished()) return;
    bool cancelled = SDL_AtomicGet(&gJob.cancel) != 0;
    if (gJob.apply) {
        app.picker = false;
        if (app.artItem < 0 || app.artItem >= (int)gItems.size()) {
            remove(gJob.dest.c_str());
            return;
        }
        Item& it = gItems[app.artItem];
        std::string dir = mediaDir(it);
        if (cancelled || !gJob.error.empty()) {
            remove(gJob.dest.c_str());
            if (!cancelled) app.showToast(gJob.error);
            return;
        }
        const char* stem = gJob.logo ? "logo" : gJob.hero ? "bg" : "cover";
        std::string ext = gJob.ext.empty() ? ".png" : gJob.ext;
        std::string final = dir + "/" + stem + ext;
        removeMediaFiles(dir, stem);
        if (rename(gJob.dest.c_str(), final.c_str()) != 0) {
            remove(gJob.dest.c_str());
            app.showToast("Não foi possível salvar a imagem no cartão SD");
            return;
        }
        if (gJob.logo) gLogos.drop(it.id);
        else if (gJob.hero) gWalls.invalidate(it.id, app.bgCur, app.bgPrev);
        else {
            if (app.bgCur == it.blur) app.bgCur = nullptr;
            if (app.bgPrev == it.blur) app.bgPrev = nullptr;
            loadIcon(it);
        }
        app.showToast("Imagem aplicada");
    } else {
        app.art.swap(gJob.results);
        if (!gJob.games.empty()) app.artGames = gJob.games;
        app.artGameId = gJob.gameId;
        if (cancelled || !gJob.error.empty()) {
            if (!cancelled) app.showToast(gJob.error);
            if (app.art.empty()) app.picker = false;
        } else {
            app.artEmpty = gJob.noImage;
        }
    }
}

static void addUser() {
    Result rc = pselShowUserCreator();
    if (R_FAILED(rc)) { app.showToast(format("Crie em Configurações do console > Usuários (0x%X)", rc)); return; }
    loadProfiles();
    clampActiveProfile();
    app.profileSel = (int)gProfiles.size();
}

// ============================================================================
//  Entrada
// ============================================================================
struct Input {
    PadState pad;
    u64 down = 0;
    float hold = 0;
    u64 held = 0;

    void init() {
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);
    }
    // inclui auto-repeticao nas direcoes
    void update(float dt) {
        padUpdate(&pad);
        down = padGetButtonsDown(&pad);
        const u64 dirs = HidNpadButton_AnyLeft | HidNpadButton_AnyRight | HidNpadButton_AnyUp | HidNpadButton_AnyDown;
        u64 now = padGetButtons(&pad) & dirs;
        if (now && now == held) {
            hold += dt;
            if (hold > 0.38f) {
                down |= now;
                hold -= 0.11f;
            }
        } else {
            hold = 0;
            held = now;
        }
    }
};
static Input gInput;

static void runAction(Action a, int arg) {
    Item* g = current();
    int sel = app.menu.sel;
    app.menu.open = false;
    switch (a) {
        case ACT_PLAY: launchGame(); break;
        case ACT_CLOSE: break;
        case ACT_BACK_SET: openSettings(); break;
        case ACT_SET_MAIN: openSettings(); break;
        case ACT_SET_NET: openNetSettings(); break;
        case ACT_SET_BT: openBtSettings(); break;
        case ACT_SET_DATA: openDataSettings(); break;
        case ACT_SET_DATA_APP: openDataAppSettings(arg); break;
        case ACT_SET_DISPLAY: openDisplaySettings(); break;
        case ACT_SET_USERS: openUsersSettings(); break;
        case ACT_USER_DETAIL: openUserDetail(arg); break;
        case ACT_SET_SYS: openSysSettings(); break;
        case ACT_SET_LAUNCHER: openLauncherSettings(); break;
        case ACT_SESSION_AUDIO:
            if (gIsQlaunch) {
                const bool enabled = enableLauncherAudio();
                openDisplaySettings(sel);
                app.showToast(enabled ? "Áudio ativo até reiniciar" : "Áudio indisponível nesta sessão");
            }
            break;
        case ACT_SFX:
            gAudio.sfxOn = !gAudio.sfxOn;
            saveConfig();
            openDisplaySettings(sel);
            break;
        case ACT_MUSIC:
            gAudio.setMusic(!gAudio.musicOn);
            saveConfig();
            openDisplaySettings(sel);
            break;
        case ACT_MUSIC_VOL: {
            int v = gAudio.musicVolPct + (arg != 0 ? arg : 10);
            if (arg == 0 && v > 100) v = 0;
            gAudio.setMusicVolPct(v);
            saveConfig();
            openDisplaySettings(sel);
            break;
        }
        case ACT_TV_RES: {
            if (!gSetSysOk) { app.showToast("Serviço setsys indisponível"); openDisplaySettings(sel); break; }
            SetSysTvSettings tvs;
            std::memset(&tvs, 0, sizeof(tvs));
            Result rc = setsysGetTvSettings(&tvs);
            if (R_SUCCEEDED(rc)) {
                int next = ((int)tvs.tv_resolution + 1) % 4;
                // SetSysTvResolution (Horizon OS): 0 = Auto, 1 = 1080p, 2 = 720p, 3 = 480p
                const char* names[4] = {"Automático", "1080p", "720p", "480p"};
                tvs.tv_resolution = (s32)next;
                rc = setsysSetTvSettings(&tvs);
                if (R_SUCCEEDED(rc)) app.showToast(std::string("Resolução da TV: ") + names[next]);
            }
            if (R_FAILED(rc)) app.showToast(format("Sem permissão p/ resolução TV (0x%X)", rc));
            openDisplaySettings(sel);
            break;
        }
        case ACT_VOLUME: {
            int v = gAudio.volumePct + (arg != 0 ? arg : 10);
            if (arg == 0 && v > 100) v = 20;
            gAudio.setVolumePct(v);
            saveConfig();
            openDisplaySettings(sel);
            break;
        }
        case ACT_BRIGHTNESS: {
            if (!gLblOk) { app.showToast("Serviço de brilho (lbl) indisponível"); openDisplaySettings(sel); break; }
            float b = 0.5f;
            lblGetCurrentBrightnessSetting(&b);
            if (arg != 0) b = clampf(b + arg / 100.0f, 0.05f, 1.0f);
            else b = b >= 0.99f ? 0.2f : std::min(1.0f, b + 0.2f);
            Result rc = lblSetCurrentBrightnessSetting(b);
            if (R_FAILED(rc)) app.showToast(format("Sem permissão para brilho (0x%X)", rc));
            openDisplaySettings(sel);
            break;
        }
        case ACT_AUTOBRIGHT: {
            if (!gLblOk) { app.showToast("Serviço lbl indisponível"); openDisplaySettings(sel); break; }
            bool en = false;
            lblIsAutoBrightnessControlEnabled(&en);
            Result rc = en ? lblDisableAutoBrightnessControl() : lblEnableAutoBrightnessControl();
            if (R_FAILED(rc)) app.showToast(format("Erro ao mudar brilho automático (0x%X)", rc));
            openDisplaySettings(sel);
            break;
        }
        case ACT_VIBRATION: {
            if (!gSetSysOk) { app.showToast("Serviço setsys indisponível"); openDisplaySettings(sel); break; }
            float vv = 1.0f;
            setsysGetVibrationMasterVolume(&vv);
            if (arg != 0) vv = clampf(vv + arg / 100.0f, 0.0f, 1.0f);
            else vv = vv >= 0.99f ? 0.0f : std::min(1.0f, vv + 0.25f);
            Result rc = setsysSetVibrationMasterVolume(vv);
            if (R_FAILED(rc)) app.showToast(format("Sem permissão para vibração (0x%X)", rc));
            openDisplaySettings(sel);
            break;
        }
        case ACT_SLEEP_HH:
        case ACT_SLEEP_TV: {
            if (!gSetSysOk) { app.showToast("Serviço setsys indisponível"); openDisplaySettings(sel); break; }
            SetSysSleepSettings sl;
            std::memset(&sl, 0, sizeof(sl));
            Result rc = setsysGetSleepSettings(&sl);
            if (R_SUCCEEDED(rc)) {
                if (a == ACT_SLEEP_HH) sl.handheld_sleep_plan = (SetSysHandheldSleepPlan)(((int)sl.handheld_sleep_plan + 1) % 6);
                else sl.console_sleep_plan = (SetSysConsoleSleepPlan)(((int)sl.console_sleep_plan + 1) % 6);
                rc = setsysSetSleepSettings(&sl);
            }
            if (R_FAILED(rc)) app.showToast(format("Sem permissão para suspensão (0x%X)", rc));
            openDisplaySettings(sel);
            break;
        }
        case ACT_SYS_THEME: {
            if (!gSetSysOk) { app.showToast("Serviço setsys indisponível"); openDisplaySettings(sel); break; }
            ColorSetId cs = ColorSetId_Dark;
            setsysGetColorSetId(&cs);
            Result rc = setsysSetColorSetId(cs == ColorSetId_Light ? ColorSetId_Dark : ColorSetId_Light);
            if (R_FAILED(rc)) app.showToast(format("Sem permissão para tema (0x%X)", rc));
            openDisplaySettings(sel);
            break;
        }
        case ACT_KEY: {
            std::string k = sgdbKey();
            if (keyboard("Chave de API do steamgriddb.com", k, 64)) {
                FILE* f = fopen(BASE_DIR "/sgdb_key.txt", "w");
                if (f) {
                    fputs(k.c_str(), f);
                    fclose(f);
                    app.showToast("Chave salva");
                }
            }
            openLauncherSettings(sel);
            break;
        }
        case ACT_UNHIDE_ALL:
            for (Item& it : gItems) it.hidden = false;
            saveLayout();
            refreshView();
            app.showToast("Itens ocultos restaurados");
            openLauncherSettings(sel);
            break;
        case ACT_CLEAR_CACHE:
            clearCache();
            app.showToast("Cache limpo");
            break;
        case ACT_PROFILES: goProfiles(); break;
        case ACT_EXIT:
            if (gIsQlaunch) app.showToast("O HOME precisa permanecer aberto.");
            else app.running = false;
            break;
        case ACT_CONTROLLERS:
            app.menu.open = false;
            app.controllersOpen = true;
            app.ctrlSel = 0;
            app.ctrlMsg.clear();
            break;
        case ACT_DISCORD:
            app.menu.open = false;
            openDiscord();
            break;
        case ACT_MII: {
            Result rc = miiLaShowMiiEdit(MiiSpecialKeyCode_Normal);
            if (R_FAILED(rc)) app.showToast(format("Editor de Miis indisponível (0x%X)", rc));
            openUsersSettings(sel);
            break;
        }
        case ACT_NEWUSER:
            addUser();
            openUsersSettings();
            break;
        case ACT_USER_USE:
            if (arg >= 0 && arg < (int)gProfiles.size()) {
                app.activeProfile = arg;
                app.showToast("Perfil ativo: " + gProfiles[arg].name);
            }
            openUsersSettings();
            break;
        case ACT_USER_NICK:
            if (arg >= 0 && arg < (int)gProfiles.size()) {
                Result rc = pselShowUserNicknameEditor(gProfiles[arg].uid);
                if (R_FAILED(rc)) app.showToast(format("Use Title Override/qlaunch para editar apelido (0x%X)", rc));
                else loadProfiles();
                clampActiveProfile();
                openUserDetail(arg);
            }
            break;
        case ACT_USER_ICON:
            if (arg >= 0 && arg < (int)gProfiles.size()) {
                Result rc = pselShowUserIconEditor(gProfiles[arg].uid);
                if (R_FAILED(rc)) app.showToast(format("Use Title Override/qlaunch para editar avatar (0x%X)", rc));
                else loadProfiles();
                clampActiveProfile();
                openUserDetail(arg);
            }
            break;
        case ACT_POWER: openPowerMenu(); break;
        case ACT_COLOR:
            gColor = (gColor + 1) % 3;
            saveConfig();
            openLauncherSettings(sel);
            break;
        case ACT_THEME:
            gTheme = (gTheme + 1) % 3;
            saveConfig();
            gAudio.loadSfx();
            gAudio.loadBgm();
            app.grid = false;
            app.topSel = 0;
            app.focus = FOCUS_GAMES;
            setTab(gRecent.empty() && gTheme != 1 ? 0 : -1);
            app.fade = 1.0f;
            app.enter = 0;
            break;
        case ACT_NET: openNetSettings(); break;
        case ACT_AIRPLANE: {
            bool wl = true;
            Result rc = MAKERESULT(Module_Libnx, 1);
            if (gNifmOk && R_SUCCEEDED(nifmIsWirelessCommunicationEnabled(&wl)))
                rc = nifmSetWirelessCommunicationEnabled(!wl);
            else if (gSetSysOk && R_SUCCEEDED(setsysGetWirelessLanEnableFlag(&wl)))
                rc = setsysSetWirelessLanEnableFlag(!wl);
            if (R_FAILED(rc)) app.showToast(format("Permissão negada p/ Modo Avião (0x%X). Use qlaunch/Admin.", rc));
            else app.showToast(!wl ? "Wi-Fi religado" : "Modo Avião ativado");
            openNetSettings(sel);
            break;
        }
        case ACT_WIFI_APPLET: {
            AppletHolder h;
            Result rc = appletCreateLibraryApplet(&h, AppletId_LibraryAppletNetConnect, LibAppletMode_AllForeground);
            if (R_SUCCEEDED(rc)) {
                rc = appletHolderStart(&h);
                if (R_SUCCEEDED(rc)) appletHolderJoin(&h);
                appletHolderClose(&h);
                gInput.init();
            }
            if (R_FAILED(rc)) app.showToast(format("Assistente Wi-Fi retornou 0x%X (abra em Title Override)", rc));
            openNetSettings(sel);
            break;
        }
        case ACT_WIFI_MANUAL: {
            std::string ssid, pass;
            if (!keyboard("Nome da rede Wi-Fi (SSID)", ssid, 32)) { openNetSettings(sel); break; }
            keyboard("Senha do Wi-Fi (vazio = aberta)", pass, 64);
            NifmNetworkProfileData prof;
            std::memset(&prof, 0, sizeof(prof));
            nifmGetCurrentNetworkProfile(&prof);
            std::memset(prof.network_name, 0, sizeof(prof.network_name));
            std::memcpy(prof.network_name, ssid.c_str(), std::min<size_t>(ssid.size(), sizeof(prof.network_name) - 1));
            std::memset(prof.wireless_setting_data.ssid, 0, sizeof(prof.wireless_setting_data.ssid));
            size_t sLen = std::min<size_t>(ssid.size(), sizeof(prof.wireless_setting_data.ssid) - 1);
            std::memcpy(prof.wireless_setting_data.ssid, ssid.c_str(), sLen);
            prof.wireless_setting_data.ssid_len = (u8)sLen;
            std::memset(prof.wireless_setting_data.passphrase, 0, sizeof(prof.wireless_setting_data.passphrase));
            std::memcpy(prof.wireless_setting_data.passphrase, pass.c_str(), std::min<size_t>(pass.size(), sizeof(prof.wireless_setting_data.passphrase) - 1));
            Uuid newUuid;
            std::memset(&newUuid, 0, sizeof(newUuid));
            Result rc = gNifmOk ? nifmSetNetworkProfile(&prof, &newUuid) : MAKERESULT(Module_Libnx, 1);
            if (R_FAILED(rc)) app.showToast(format("Não foi possível salvar perfil Wi-Fi (0x%X). Requer nifm:a/qlaunch.", rc));
            else app.showToast("Perfil Wi-Fi salvo: " + ssid);
            openNetSettings(sel);
            break;
        }
        case ACT_BT_TOGGLE: {
            if (!gSetSysOk) { app.showToast("Serviço setsys indisponível"); openBtSettings(sel); break; }
            bool en = true;
            setsysGetBluetoothEnableFlag(&en);
            Result rc = setsysSetBluetoothEnableFlag(!en);
            if (R_FAILED(rc)) app.showToast(format("Sem permissão para Bluetooth (0x%X)", rc));
            else app.showToast(!en ? "Bluetooth ativado" : "Bluetooth desativado");
            openBtSettings(sel);
            break;
        }
        case ACT_BT_PROBE: {
            Result r1 = btmInitialize();
            if (R_SUCCEEDED(r1)) btmExit();
            Result r2 = btdrvInitialize();
            if (R_SUCCEEDED(r2)) btdrvExit();
            app.showToast(format("btm: 0x%X  |  btdrv: 0x%X", r1, r2));
            openBtSettings(sel);
            break;
        }
        case ACT_APP_DEL_ASK:
            if (arg >= 0 && arg < (int)gItems.size()) {
                openMenu("Desinstalar software?", {
                    gItems[arg].name,
                    "O aplicativo será apagado completamente do console."
                }, {
                    {"Confirmar desinstalação", ACT_APP_DEL_DO, arg},
                    {"Cancelar", ACT_SET_DATA_APP, arg}
                });
            }
            break;
        case ACT_APP_DEL_DO:
            if (arg >= 0 && arg < (int)gItems.size()) {
                u64 tid = gItems[arg].id;
                Result rc = gNsOk ? nsDeleteApplicationCompletely(tid) : MAKERESULT(Module_Libnx, 1);
                if (R_FAILED(rc)) {
                    app.showToast(format("Falha ao desinstalar (0x%X). Requer permissão ns.", rc));
                    openDataAppSettings(arg);
                } else {
                    if (app.bgCur == gItems[arg].blur) app.bgCur = nullptr;
                    if (app.bgPrev == gItems[arg].blur) app.bgPrev = nullptr;
                    dropIcon(gItems[arg]);
                    gItems.erase(gItems.begin() + arg);
                    saveLayout();
                    refreshView();
                    app.showToast("Software desinstalado");
                    openDataSettings();
                }
            }
            break;
        case ACT_SAVE_DEL_ASK1:
            if (arg >= 0 && arg < (int)gItems.size()) {
                openMenu("Apagar saves? (1/2)", {
                    gItems[arg].name,
                    "Todos os dados salvos do perfil ativo serão perdidos!"
                }, {
                    {"Sim, continuar", ACT_SAVE_DEL_ASK2, arg},
                    {"Cancelar", ACT_SET_DATA_APP, arg}
                });
            }
            break;
        case ACT_SAVE_DEL_ASK2:
            if (arg >= 0 && arg < (int)gItems.size()) {
                openMenu("CONFIRMAÇÃO FINAL (2/2)", {
                    gItems[arg].name,
                    "Esta ação NÃO pode ser desfeita. Apagar save agora?"
                }, {
                    {"APAGAR SAVE AGORA", ACT_SAVE_DEL_DO, arg},
                    {"Cancelar", ACT_SET_DATA_APP, arg}
                });
            }
            break;
        case ACT_SAVE_DEL_DO:
            if (arg >= 0 && arg < (int)gItems.size()) {
                FsSaveDataAttribute attr;
                std::memset(&attr, 0, sizeof(attr));
                attr.application_id = gItems[arg].id;
                attr.save_data_type = FsSaveDataType_Account;
                if (app.activeProfile >= 0 && app.activeProfile < (int)gProfiles.size())
                    attr.uid = gProfiles[app.activeProfile].uid;
                Result rc = fsDeleteSaveDataFileSystemBySaveDataAttribute(FsSaveDataSpaceId_User, &attr);
                if (R_FAILED(rc)) app.showToast(format("Falha ao apagar save (0x%X)", rc));
                else app.showToast("Save apagado com sucesso");
                openDataAppSettings(arg);
            }
            break;
        case ACT_SLEEP: {
            gSleepRequested = true;
            Result rc = appletStartSleepSequence(true);
            if (R_FAILED(rc)) app.showToast(format("Repouso indisponível neste modo (0x%X)", rc));
            break;
        }
        case ACT_REBOOT_ASK:
            openMenu("Reiniciar (Hekate)?", {"O Switch fará warm-reboot direto para o Hekate."}, {
                {"Confirmar reinicialização", ACT_REBOOT},
                {"Cancelar", ACT_SET_SYS}
            });
            break;
        case ACT_REBOOT:
            renderPowerBanner("Reiniciando para o Hekate...", "Encerrando interface e aplicando payload...");
            gPowerExit = PWR_REBOOT_HEKATE;
            app.running = false;
            break;
        case ACT_PAYLOAD_ASK:
            openMenu("Reiniciar (Hekate)?", {
                "Envia reboot_payload.bin ou update.bin sem perder o desbloqueio."
            }, {
                {"Confirmar reboot (Hekate)", ACT_PAYLOAD},
                {"Cancelar", ACT_SET_SYS}
            });
            break;
        case ACT_PAYLOAD:
            renderPowerBanner("Reiniciando para o Hekate...", "Encerrando interface e aplicando payload...");
            gPowerExit = PWR_REBOOT_HEKATE;
            app.running = false;
            break;
        case ACT_SHUTDOWN_ASK:
            openMenu("Desligar console?", {"O Nintendo Switch será desligado."}, {
                {"Confirmar desligamento", ACT_SHUTDOWN},
                {"Cancelar", ACT_SET_SYS}
            });
            break;
        case ACT_SHUTDOWN:
            renderPowerBanner("Desligando o Nintendo Switch...", "Encerrando processos com segurança...");
            gPowerExit = PWR_SHUTDOWN;
            app.running = false;
            break;
        case ACT_COVER:
        case ACT_LOGO:
        case ACT_BACKGROUND:
            if (g) {
                app.artHero = a == ACT_BACKGROUND;
                app.artLogo = a == ACT_LOGO;
                app.artItem = gView[app.game];
                openMenu(app.artLogo ? "Escolher logo" : app.artHero ? "Trocar fundo" : "Trocar capa", {},
                         {{"Buscar no SteamGridDB", ACT_SRC_SGDB}, {"Minhas imagens", ACT_SRC_LOCAL}, {"Cancelar", ACT_CLOSE}});
            }
            break;
        case ACT_SRC_SGDB:
            if (app.artItem >= 0 && app.artItem < (int)gItems.size()) searchArt(gItems[app.artItem].name);
            break;
        case ACT_SRC_LOCAL: localArt(); break;
        case ACT_RESTORE_ART:
            if (g) {
                std::string dir = mediaDir(*g);
                removeBackgrounds(dir);
                removeMediaFiles(dir, "cover");
                removeMediaFiles(dir, "logo");
                gLogos.drop(g->id);
                gWalls.invalidate(g->id, app.bgCur, app.bgPrev);
                if (app.bgCur == g->blur) app.bgCur = nullptr;
                if (app.bgPrev == g->blur) app.bgPrev = nullptr;
                loadIcon(*g);
                app.showToast("Imagens originais restauradas");
            }
            break;
        case ACT_MOVE_TAB:
            if (g) {
                g->tab = arg;
                saveLayout();
                app.showToast(std::string("Movido para ") + TAB_NAMES[arg + 1]);
                refreshView();
            }
            break;
        case ACT_MOVE_FIRST:
            if (g) {
                int low = 0;
                for (const Item& it : gItems) low = std::min(low, it.order);
                g->order = low - 1;
                saveLayout();
                app.game = 0;
                refreshView();
            }
            break;
        case ACT_RENAME:
            if (g) {
                std::string n = g->name;
                if (keyboard("Novo nome", n, 80)) {
                    g->name = n;
                    saveLayout();
                }
            }
            break;
        case ACT_HIDE:
            if (g) {
                g->hidden = true;
                saveLayout();
                app.showToast("Oculto. Restaure em Configurações");
                refreshView();
            }
            break;
        case ACT_QHOME_ASK: {
            const bool enable = arg != 0;
            if (gIsQlaunch || !gBootFsMounted || (!enable && !home::ours(home::live))) {
                openMenu("HOME protegido", {
                    "Nenhum arquivo será alterado.",
                    "Use o NRO original ou o guia de recuperação no PC."
                }, {{"Voltar", ACT_BACK_SET}});
                break;
            }
            openMenu(enable ? "HOME experimental" : "Desativar este HOME", {
                enable ? "Faça backup antes. Um erro pode impedir o início."
                       : "A pasta será movida para ps5launcher-disabled.",
                "É necessário reiniciar manualmente depois."
            }, {{"Cancelar", ACT_BACK_SET},
                {enable ? "Já fiz backup. Ativar" : "Desativar", ACT_QHOME_DO, arg}});
            break;
        }
        case ACT_QHOME_DO: {
            std::string err;
            if (gIsQlaunch || !gBootFsMounted) { openSettings(); break; }
            if (!home::change(arg != 0, err)) {
                openMenu("Alteração bloqueada", {err}, {{"Voltar", ACT_BACK_SET}});
            } else {
                openMenu("Alteração gravada no SD", {
                    "Saia com + e reinicie manualmente.",
                    "Se travar, use o guia de recuperação no PC."
                }, {{"Voltar", ACT_BACK_SET}});
            }
            break;
        }
        case ACT_APP_RESUME:
            if (gIsQlaunch && gHasRunningApp) {
                if (appletApplicationCheckFinished(&gRunningApp)) {
                    clearRunningApp();
                    app.showToast("O jogo já foi encerrado.");
                } else {
                    Result rc = appletApplicationRequestForApplicationToGetForeground(&gRunningApp);
                    if (R_SUCCEEDED(rc)) gGameInFront = true;
                    if (R_FAILED(rc)) app.showToast(format("Falha ao retomar o jogo (0x%X)", rc));
                }
            }
            break;
        case ACT_APP_CLOSE:
            if (gIsQlaunch && gHasRunningApp) {
                if (!appletApplicationCheckFinished(&gRunningApp)) {
                    Result rc = appletApplicationRequestExit(&gRunningApp);
                    if (R_FAILED(rc)) app.showToast(format("Falha ao fechar (0x%X)", rc));
                    else app.showToast("Encerramento solicitado.");
                    break;
                }
                clearRunningApp();
                app.showToast("Jogo encerrado.");
            }
            break;
        default: break;
    }
}

static void handleInput(u64 k) {
    bool left = k & HidNpadButton_AnyLeft, right = k & HidNpadButton_AnyRight;
    bool up = k & HidNpadButton_AnyUp, dn = k & HidNpadButton_AnyDown;
    bool a = k & HidNpadButton_A, b = k & HidNpadButton_B;

    if (app.locked) {
        if (k) { app.locked = false; app.fade = 1.0f; gAudio.play(SFX_SELECT); }
        return;
    }
    if (k & HidNpadButton_Plus) {
        if (!gIsQlaunch) app.running = false;
        return;
    }
    if (app.launchTime > 0) return;

    if (gJob.busy()) {
        if (b) SDL_AtomicSet(&gJob.cancel, 1);
        return;
    }
    if (app.controllersOpen) {
        if (up && app.ctrlSel > 0) { app.ctrlSel--; gAudio.play(SFX_MOVE); }
        if (dn && app.ctrlSel < 3) { app.ctrlSel++; gAudio.play(SFX_MOVE); }
        if (b) { app.controllersOpen = false; gAudio.play(SFX_BACK); }
        else if (a) {
            gAudio.play(SFX_SELECT);
            if (app.ctrlSel == 0 || app.ctrlSel == 2) {
                HidLaControllerSupportArg arg2;
                hidLaCreateControllerSupportArg(&arg2);
                arg2.hdr.player_count_min = 1;
                arg2.hdr.player_count_max = 4;
                arg2.hdr.enable_take_over_connection = 0;
                arg2.hdr.enable_left_justify = 1;
                arg2.hdr.enable_permit_joy_dual = 1;
                arg2.hdr.enable_single_mode = 0;
                HidLaControllerSupportResultInfo info;
                std::memset(&info, 0, sizeof(info));
                padConfigureInput(4, HidNpadStyleSet_NpadStandard);
                Result rc = (app.ctrlSel == 0) ? hidLaShowControllerSupportForSystem(&info, &arg2, true) : MAKERESULT(Module_Libnx, 1);
                if (R_FAILED(rc)) rc = hidLaShowControllerSupport(&info, &arg2);
                gInput.init();
                if (R_FAILED(rc)) {
                    if (appletGetAppletType() == AppletType_LibraryApplet)
                        app.ctrlMsg = "Abra via Title Override (segure R em um jogo) para emparelhar controles.";
                    else
                        app.ctrlMsg = format("Applet de controles retornou 0x%X", rc);
                } else {
                    app.ctrlMsg = "Configuração de controles atualizada.";
                }
            } else if (app.ctrlSel == 1) {
                // Vibracao real nos controles conectados ("Procurar controles")
                app.rumbleCount = 0;
                struct VibTarget { HidNpadIdType id; HidNpadStyleTag tag; };
                const VibTarget targets[3] = {
                    {HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey},
                    {HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual},
                    {HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld}
                };
                const HidVibrationValue vals[2] = {
                    {0.75f, 160.0f, 0.75f, 320.0f},
                    {0.75f, 160.0f, 0.75f, 320.0f}
                };
                int found = 0;
                for (const auto& t : targets) {
                    if (app.rumbleCount + 2 > 6) break;
                    HidVibrationDeviceHandle vh[2] = {};
                    if (R_SUCCEEDED(hidInitializeVibrationDevices(vh, 2, t.id, t.tag))) {
                        if (R_SUCCEEDED(hidSendVibrationValues(vh, vals, 2))) {
                            app.rumbleHandles[app.rumbleCount++] = vh[0];
                            app.rumbleHandles[app.rumbleCount++] = vh[1];
                            found++;
                        }
                    }
                }
                app.rumbleTime = found > 0 ? 0.65f : 0.0f;
                app.ctrlMsg = found > 0 ? "Vibrando controles conectados..." : "Nenhum controle disponível para vibrar.";
            } else {
                app.controllersOpen = false;
            }
        }
        return;
    }
    if (app.discordOpen) {
        if (gDiscord.accountsOpen) {
            const int n = (int)gDiscord.accounts.size(), total = n + 3;  // contas + QR + token + sair
            if (up && gDiscord.accountSel > 0) { gDiscord.accountSel--; gAudio.play(SFX_MOVE); }
            if (dn && gDiscord.accountSel < total - 1) { gDiscord.accountSel++; gAudio.play(SFX_MOVE); }
            if (b || (k & HidNpadButton_Y)) { gDiscord.accountsOpen = false; gAudio.play(SFX_BACK); }
            else if (a && !gDiscord.clientBusy) {
                const int sel = gDiscord.accountSel;
                gAudio.play(SFX_SELECT);
                gDiscord.accountsOpen = false;
                if (sel < n) {
                    const std::string tok = gDiscord.accounts[sel].token;
                    gDiscord.stopAuth();
                    gDiscord.guilds.clear();
                    gDiscord.channels.clear();
                    gDiscord.messages.clear();
                    gDiscord.activeChanId.clear();
                    gDiscord.col = 0;
                    gDiscord.setToken(tok);
                } else if (sel == n) {
                    gDiscord.disconnect();  // a conta continua salva na lista
                    gDiscord.startAuth();
                } else if (sel == n + 1) {
                    std::string tok;
                    if (keyboard("Token do Discord", tok, 256)) gDiscord.setToken(tok);
                } else {
                    gDiscord.signOut();
                }
            }
            return;
        }
        if (k & HidNpadButton_ZL) {
            app.discordOpen = false;
            gAudio.play(SFX_BACK);
            return;
        }
        if (b) {  // volta um nivel; na primeira coluna, fecha
            if (gDiscord.connected && gDiscord.col > 0) gDiscord.col--;
            else app.discordOpen = false;
            gAudio.play(SFX_BACK);
            return;
        }
        if (!gDiscord.connected) {
            if (k & HidNpadButton_Y) {
                gDiscord.accountsOpen = true;
                gDiscord.accountSel = 0;
                gAudio.play(SFX_SELECT);
            } else if (a) {
                gDiscord.startAuth();
                gAudio.play(SFX_SELECT);
            }
            return;
        }
        // Navegacao do cliente Discord completo (3 colunas: L/R ou D-Pad Esquerda/Direita)
        if ((k & HidNpadButton_L) || left) { if (gDiscord.col > 0) { gDiscord.col--; gAudio.play(SFX_MOVE); } return; }
        if ((k & HidNpadButton_R) || right) { if (gDiscord.col < 2) { gDiscord.col++; gAudio.play(SFX_MOVE); } return; }
        if (k & HidNpadButton_Y) {
            gDiscord.accountsOpen = true;
            gDiscord.accountSel = 0;
            gAudio.play(SFX_SELECT);
            return;
        }
        if (k & HidNpadButton_X) {  // responder a mensagem destacada
            const int idx = (int)gDiscord.messages.size() - 1 - gDiscord.chatScroll;
            if (gDiscord.col == 2 && idx >= 0 && !gDiscord.activeChanId.empty() && !gDiscord.clientBusy) {
                const std::string msgId = gDiscord.messages[idx].id;
                const std::string guide = "Responder " + gDiscord.messages[idx].author;
                std::string text;
                if (keyboard(guide.c_str(), text, 220) && !text.empty()) {
                    gDiscord.startApi(Discord::API_SEND, gDiscord.activeChanId, text, msgId);
                    gDiscord.chatScroll = 0;
                    gAudio.play(SFX_SELECT);
                }
            }
            return;
        }
        if (gDiscord.col == 0) {
            int ng = (int)gDiscord.guilds.size();
            if (up && gDiscord.guildSel > 0) { gDiscord.guildSel--; gAudio.play(SFX_MOVE); }
            if (dn && gDiscord.guildSel < ng - 1) { gDiscord.guildSel++; gAudio.play(SFX_MOVE); }
            if (a && ng > 0 && !gDiscord.clientBusy) {
                gDiscord.activeGuildId = gDiscord.guilds[gDiscord.guildSel].id;
                gDiscord.chanSel = 0;
                gDiscord.chatScroll = 0;
                gDiscord.messages.clear();
                gDiscord.startApi(Discord::API_CHANNELS, gDiscord.activeGuildId);
                gDiscord.col = 1;
                gAudio.play(SFX_SELECT);
            }
        } else if (gDiscord.col == 1) {
            int nc = (int)gDiscord.channels.size();
            if (up && gDiscord.chanSel > 0) { gDiscord.chanSel--; gAudio.play(SFX_MOVE); }
            if (dn && gDiscord.chanSel < nc - 1) { gDiscord.chanSel++; gAudio.play(SFX_MOVE); }
            if (a && nc > 0 && !gDiscord.clientBusy) {
                gDiscord.activeChanId = gDiscord.channels[gDiscord.chanSel].id;
                gDiscord.activeChanName = gDiscord.channels[gDiscord.chanSel].name;
                gDiscord.chatScroll = 0;
                gDiscord.startApi(Discord::API_MESSAGES, gDiscord.activeChanId);
                gDiscord.col = 2;
                gAudio.play(SFX_SELECT);
            }
        } else {
            if (up && gDiscord.chatScroll < (int)gDiscord.messages.size() - 1) { gDiscord.chatScroll++; gAudio.play(SFX_MOVE); }
            if (dn && gDiscord.chatScroll > 0) { gDiscord.chatScroll--; gAudio.play(SFX_MOVE); }
            if (a && !gDiscord.activeChanId.empty() && !gDiscord.clientBusy) {
                std::string text;
                if (keyboard("Enviar mensagem", text, 220) && !text.empty()) {
                    gDiscord.startApi(Discord::API_SEND, gDiscord.activeChanId, text);
                    gDiscord.chatScroll = 0;
                    gAudio.play(SFX_SELECT);
                }
            }
        }
        return;
    }
    if (app.menu.open) {
        int n = (int)app.menu.items.size();
        if (up && app.menu.sel > 0) { app.menu.sel--; gAudio.play(SFX_MOVE); }
        if (dn && app.menu.sel < n - 1) { app.menu.sel++; gAudio.play(SFX_MOVE); }
        if ((left || right) && n && app.menu.items[app.menu.sel].slider >= 0) {
            MenuItem m = app.menu.items[app.menu.sel];
            int step = (m.action == ACT_MUSIC_VOL) ? 10 : 5;
            int delta = right ? step : -step;
            gAudio.play(SFX_MOVE);
            runAction(m.action, delta);
            return;
        }
        if (b) {
            gAudio.play(SFX_BACK);
            switch (app.menu.page) {
                case SET_NET: case SET_BT: case SET_DATA: case SET_DISPLAY: case SET_USERS: case SET_SYS: case SET_LAUNCHER:
                    openSettings();
                    break;
                case SET_DATA_APP: openDataSettings(); break;
                case SET_USER_DETAIL: openUsersSettings(); break;
                default: app.menu.open = false; break;
            }
        } else if (a && n) {
            MenuItem m = app.menu.items[app.menu.sel];
            if (m.action != ACT_PLAY) gAudio.play((m.action == ACT_CLOSE || m.action == ACT_BACK_SET) ? SFX_BACK : SFX_SELECT);
            runAction(m.action, m.arg);
        }
        return;
    }
    if (app.picker) {
        const bool rename = (k & HidNpadButton_X) || (app.artEmpty && a);
        const bool choosing = app.artOnline && app.artGameId.empty() && !app.artGames.empty() && !app.artEmpty;
        if (b) {
            // volta para a lista de jogos antes de fechar
            if (app.artOnline && !app.artGameId.empty() && app.artGames.size() > 1) {
                freeArt();
                app.artGameId.clear();
                app.artEmpty = false;
                app.artPage = 0;
            } else {
                app.picker = false;
                freeArt();
            }
            gAudio.play(SFX_BACK);
        } else if (rename) {
            std::string term = app.artOnline ? app.artTerm : "";
            if (term.empty() && app.artItem >= 0 && app.artItem < (int)gItems.size()) term = gItems[app.artItem].name;
            if (keyboard("Nome do jogo no SteamGridDB", term, 80)) searchArt(term);
        } else if (choosing) {
            const int ng = (int)app.artGames.size();
            if (up && app.artGameSel > 0) { app.artGameSel--; gAudio.play(SFX_MOVE); }
            if (dn && app.artGameSel < ng - 1) { app.artGameSel++; gAudio.play(SFX_MOVE); }
            if (a) {
                app.artGameId = app.artGames[app.artGameSel].first;
                app.artPage = 0;
                gAudio.play(SFX_SELECT);
                fetchArt();
            }
        } else if (k & HidNpadButton_Y) {
            // alterna capa -> fundo -> logo
            if (!app.artHero && !app.artLogo) app.artHero = true;
            else if (app.artHero) { app.artHero = false; app.artLogo = true; }
            else app.artLogo = false;
            app.artPage = 0;
            gAudio.play(SFX_TAB);
            if (app.artOnline) fetchArt();
        } else if (app.artOnline && (k & (HidNpadButton_L | HidNpadButton_R))) {
            const int next = app.artPage + ((k & HidNpadButton_R) ? 1 : -1);
            if (next >= 0 && !(app.artEmpty && next > app.artPage)) {
                app.artPage = next;
                gAudio.play(SFX_TAB);
                fetchArt();
            }
        } else {
            const int n = (int)app.art.size(), cols = (app.artHero || app.artLogo) ? 2 : 5;
            if (left && app.artSel > 0) { app.artSel--; gAudio.play(SFX_MOVE); }
            if (right && app.artSel < n - 1) { app.artSel++; gAudio.play(SFX_MOVE); }
            if (up && app.artSel >= cols) { app.artSel -= cols; gAudio.play(SFX_MOVE); }
            if (dn && app.artSel < n - 1) { app.artSel = std::min(n - 1, app.artSel + cols); gAudio.play(SFX_MOVE); }
            if (a && n) { gAudio.play(SFX_SELECT); applyArt(); }
        }
        return;
    }
    if (app.albumPos >= 0) {
        int n = (int)app.album.size();
        if (left && app.albumPos > 0) showAlbum(app.albumPos - 1);
        else if (right && app.albumPos < n - 1) showAlbum(app.albumPos + 1);
        if (b) { showAlbum(-1); gAudio.play(SFX_BACK); }
        return;
    }

    if (app.screen == SCR_PROFILES) {
        if (app.powerFocus) {
            if (up || b) { app.powerFocus = false; gAudio.play(SFX_MOVE); }
            else if (a) { gAudio.play(SFX_SELECT); openPowerMenu(); }
            return;
        }
        int n = (int)gProfiles.size() + 1;
        if (left && app.profileSel > 0) { app.profileSel--; gAudio.play(SFX_MOVE); }
        if (right && app.profileSel < n - 1) { app.profileSel++; gAudio.play(SFX_MOVE); }
        if (dn) { app.powerFocus = true; gAudio.play(SFX_MOVE); }
        if (a) {
            gAudio.play(SFX_SELECT);
            if (app.profileSel == 0) {
                addUser();
            } else {
                app.activeProfile = app.profileSel - 1;
                app.screen = SCR_HOME;
                app.fade = 1.0f;
                setTab(gRecent.empty() && gTheme != 1 ? 0 : -1);
            }
        }
        return;
    }

    // ---- HOME ----
    if (k & HidNpadButton_ZL) {
        openDiscord();
        gAudio.play(SFX_SELECT);
        return;
    }
    if (gTheme != 1 && (k & HidNpadButton_L) && app.tab > -1) { setTab(app.tab - 1); gAudio.play(SFX_TAB); return; }
    if (gTheme != 1 && (k & HidNpadButton_R) && app.tab < 2) { setTab(app.tab + 1); gAudio.play(SFX_TAB); return; }
    if (k & HidNpadButton_Y) {
        setGrid(!app.grid);
        gAudio.play(SFX_TAB);
        return;
    }
    if (app.grid) {
        int n = (int)gView.size();
        if (b) { setGrid(false); gAudio.play(SFX_BACK); }
        else if ((k & HidNpadButton_X) && current()) openOptions();
        else if (left) selectGame(app.game - 1);
        else if (right) selectGame(app.game + 1);
        else if (up) selectGame(app.game - 6);
        else if (dn && app.game / 6 < (n - 1) / 6) selectGame(std::min(n - 1, app.game + 6));
        else if (a) launchGame();
        return;
    }
    if (b) {
        if (gTheme == 1 && app.tab >= 0) { gAudio.play(SFX_BACK); setTab(-1); }
        else app.focus = FOCUS_GAMES;
        return;
    }
    if (gIsQlaunch && gHasRunningApp) {
        if (k & HidNpadButton_X) {
            gAudio.play(SFX_BACK);
            runAction(ACT_APP_CLOSE, 0);
            return;
        }
        if (a && app.focus == FOCUS_GAMES) {
            gAudio.play(SFX_SELECT);
            runAction(ACT_APP_RESUME, 0);
            return;
        }
    }
    if ((k & HidNpadButton_X) && current()) {
        gAudio.play(SFX_SELECT);
        openOptions();
        return;
    }

    if (gTheme == 1 && app.focus == FOCUS_TOP) {
        if (left && app.topSel > 0) { app.topSel--; gAudio.play(SFX_MOVE); }
        if (right && app.topSel < 6) { app.topSel++; gAudio.play(SFX_MOVE); }
        if (dn) { app.focus = FOCUS_GAMES; gAudio.play(SFX_MOVE); }
        if (a) {
            gAudio.play(SFX_SELECT);
            switch (app.topSel) {
                case 0: searchGame(); break;
                case 1: openAlbum(); if (app.albumPos == 0) showAlbum(0); break;
                case 2: runAction(ACT_CONTROLLERS, 0); break;
                case 3: runAction(ACT_NET, 0); break;
                case 4: goProfiles(); break;
                case 5: openSettings(); break;
                default: openPowerMenu(); break;
            }
        }
        return;
    }
    switch (app.focus) {
        case FOCUS_TOP:
            if (left && app.topSel > 0) { app.topSel--; gAudio.play(SFX_MOVE); }
            if (right && app.topSel < 2) { app.topSel++; gAudio.play(SFX_MOVE); }
            if (dn) { app.focus = FOCUS_GAMES; gAudio.play(SFX_MOVE); }
            if (a) {
                gAudio.play(SFX_SELECT);
                if (app.topSel == 0) searchGame();
                else if (app.topSel == 1) openSettings();
                else goProfiles();
            }
            break;
        case FOCUS_GAMES:
            if (left) selectGame(app.game - 1);
            if (right) selectGame(app.game + 1);
            if (up) { app.focus = FOCUS_TOP; gAudio.play(SFX_MOVE); }
            if (dn && current() && current()->kind != K_LIBRARY && gTheme != 1) { app.focus = FOCUS_BUTTONS; app.buttonSel = 0; gAudio.play(SFX_MOVE); }
            if (a) launchGame();
            break;
        case FOCUS_BUTTONS:
            if (left && app.buttonSel > 0) { app.buttonSel--; gAudio.play(SFX_MOVE); }
            if (right && app.buttonSel < 1) { app.buttonSel++; gAudio.play(SFX_MOVE); }
            if (up) { app.focus = FOCUS_GAMES; gAudio.play(SFX_MOVE); }
            if (dn) { app.focus = FOCUS_CARDS; app.cardSel = 0; gAudio.play(SFX_MOVE); }
            if (a) {
                if (app.buttonSel == 0) launchGame();
                else { gAudio.play(SFX_SELECT); openOptions(); }
            }
            break;
        case FOCUS_CARDS:
            if (left && app.cardSel > 0) { app.cardSel--; gAudio.play(SFX_MOVE); }
            if (right && app.cardSel < 1) { app.cardSel++; gAudio.play(SFX_MOVE); }
            if (up) { app.focus = FOCUS_BUTTONS; gAudio.play(SFX_MOVE); }
            if (a && current()) {
                gAudio.play(SFX_SELECT);
                const Item& g = *current();
                if (app.cardSel == 0)
                    openMenu("Resumo",
                             {ellipsize(g.name, 20, false, 540), "Publicadora: " + ellipsize(g.publisher, 20, false, 400),
                              "Versão: " + (g.version.empty() ? std::string("-") : g.version),
                              g.kind == K_BREW ? ellipsize(g.path, 20, false, 540) : "Title ID: " + titleHex(g.id)},
                             {{"Fechar", ACT_CLOSE}});
                else {
                    openAlbum();
                    if (app.albumPos == 0) showAlbum(0);
                }
            }
            break;
    }
}

// ============================================================================
//  Atualizacao
// ============================================================================
static void update(float dt) {
    gTime += dt;
    updateParticles(dt);
    app.fade = std::max(0.0f, app.fade - dt * 1.8f);
    app.toastTime = std::max(0.0f, app.toastTime - dt);
    app.returnTime = std::max(0.0f, app.returnTime - dt);
    app.profileAnim = approachf(app.profileAnim, (float)app.profileSel, 12, dt);
    app.gameAnim = approachf(app.gameAnim, (float)app.game, 14, dt);
    app.cardsAnim = approachf(app.cardsAnim, app.focus == FOCUS_CARDS ? 1.0f : 0.0f, 12, dt);
    app.parallax = approachf(app.parallax, 0, 4, dt);
    app.enter = approachf(app.enter, 1, 7, dt);
    if (app.menu.open && app.menu.full && gTheme != 1) {
        const int visible = 6;
        int first = std::max(0, app.menu.sel - (visible - 2));
        if (first + visible > (int)app.menu.items.size())
            first = std::max(0, (int)app.menu.items.size() - visible);
        app.settingsAnim = approachf(app.settingsAnim, (float)(app.menu.sel - first), 16.0f, dt);
        app.settingsEnter = approachf(app.settingsEnter, 1.0f, 10.0f, dt);
    }
    app.hx = approachf(app.hx, (float)(app.game % 18 % 6), 18, dt);
    app.hy = approachf(app.hy, (float)(app.game % 18 / 6), 18, dt);
    int gridPage = app.game / 18;
    if (app.lastGridPage != gridPage) {
        app.lastGridPage = gridPage;
        app.hx = (float)(app.game % 18 % 6);
        app.hy = (float)(app.game % 18 / 6);
    }
    app.bgT = std::min(1.0f, app.bgT + dt * 2.2f);

    if (gHasRunningApp && appletApplicationCheckFinished(&gRunningApp)) {
        clearRunningApp();
        gQlaunchNeedForeground = true;
    }

    if (app.launchTime > 0) {
        app.launchTime += dt;
        Item* l = current();
        const bool home = gIsQlaunch || gAppletType == AppletType_SystemApplet;
        Result rc = 0;
        // Prepara o jogo logo no inicio da animacao e inicia assim que ela termina.
        if (l && home && !gLaunchPrepared && !app.launchSent && app.launchTime > 0.4f) {
            rc = prepareApp(l->id);
        }
        if (l && R_SUCCEEDED(rc) && !app.launchSent && app.launchTime >= LAUNCH_SECONDS) {
            app.launchSent = true;
            if (home) {
                appletUnlockForeground();
                rc = appletApplicationStart(&gRunningApp);
                if (R_SUCCEEDED(rc)) {
                    const Result fg = appletApplicationRequestForApplicationToGetForeground(&gRunningApp);
                    gGameInFront = R_SUCCEEDED(fg);
                    if (R_FAILED(fg)) app.showToast(format("Falha de foco (0x%X). Use A para retomar.", fg));
                    gLaunchPrepared = false;
                    gHasRunningApp = true;
                    gRunningAppId = l->id;
                    gReturnArtId = l->id;
                    gRunningAppName = l->name;
                    addRecent(l->key);
                    app.launchTime = 0;
                }
            } else {
                rc = appletRequestLaunchApplication(l->id, nullptr);
                if (R_SUCCEEDED(rc)) addRecent(l->key);
            }
        }
        if (R_FAILED(rc)) {
            discardPreparedApp();
            app.launchTime = 0;
            app.showToast(format("Não foi possível iniciar o jogo (0x%X)", rc));
        }
        if (app.launchTime > 10.0f) {
            discardPreparedApp();
            app.launchTime = 0;
            app.showToast("O sistema não iniciou o jogo");
        }
    }

    if (app.rumbleTime > 0.0f) {
        app.rumbleTime -= dt;
        if (app.rumbleTime <= 0.0f && app.rumbleCount > 0) {
            HidVibrationValue stop[6];
            for (int i = 0; i < app.rumbleCount; i++) stop[i] = {0.0f, 160.0f, 0.0f, 320.0f};
            hidSendVibrationValues(app.rumbleHandles, stop, app.rumbleCount);
            app.rumbleCount = 0;
        }
    }
    pollJob();
    gDiscord.poll(app.discordOpen);
    Item* g = current();
    if (g) app.selTime += dt;
    // Adia upload/descarte de texturas e leitura em SD enquanto o usuario rola rapido
    if (gAllowHomeArtwork && app.selTime >= 0.16f) gLogos.poll();
    if (app.screen == SCR_HOME && gTheme != 1 && !app.grid && g && app.selTime > 0.22f) {
        // carrega o logo atual e depois os vizinhos, um de cada vez
        const int order[3] = {app.game, app.game + 1, app.game - 1};
        for (int i : order) {
            if (i < 0 || i >= (int)gView.size()) continue;
            SDL_Texture* t;
            if (!gLogos.get(gItems[gView[i]].id, t)) {
                gLogos.request(gItems[gView[i]].id);
                break;
            }
        }
    }
    if (gAllowHomeArtwork && app.selTime >= 0.20f) gWalls.poll(app.bgCur, app.bgPrev);
    SDL_Texture* want = nullptr;
    if (g) {
        // espera a selecao estabilizar antes de buscar
        if (app.screen == SCR_HOME && gTheme != 1 && app.selTime > 0.35f) gWalls.request(g->id);
        want = gWalls.get(g->id);
        // mantem o fundo anterior enquanto o novo carrega (evita pisca e duplo fade pesado)
        if (!want) want = (app.bgCur && app.selTime < 0.70f && !gWalls.failedAt.count(g->id)) ? app.bgCur : g->blur;
    }
    if (want != app.bgCur) {
        app.bgPrev = app.bgCur;
        app.bgCur = want;
        app.bgT = 0;
    }
}

// ============================================================================
//  Glifos oficiais dos botoes (fonte NintendoExt do proprio console)
// ============================================================================
static TTF_Font* gExtFont = nullptr;
static std::map<u16, SDL_Texture*> gGlyphs;

static float drawGlyph(u16 code, float x, float y) {
    if (!gExtFont) return 0;
    SDL_Texture*& t = gGlyphs[code];
    if (!t) {
        SDL_Surface* s = TTF_RenderGlyph_Blended(gExtFont, code, WHITE);
        if (!s) return 0;
        t = SDL_CreateTextureFromSurface(gRen, s);
        SDL_FreeSurface(s);
    }
    int w = 0, h = 0;
    if (!t || SDL_QueryTexture(t, nullptr, nullptr, &w, &h) != 0) return 0;
    SDL_Rect d = {(int)x, (int)y, w, h};
    SDL_RenderCopy(gRen, t, nullptr, &d);
    return (float)w;
}

// dicas alinhadas a direita: {glifo, texto}
static void drawHints(const std::vector<std::pair<u16, const char*>>& hints) {
    float x = SCREEN_W - 36;
    for (int i = (int)hints.size() - 1; i >= 0; i--) {
        x -= textWidth(hints[i].second, 18);
        drawText(hints[i].second, x, 678, 18, WHITE);
        x -= 30;
        drawGlyph(hints[i].first, x, 679);
        x -= 22;
    }
}

static const u16 GLYPH_A = 0xE0E0, GLYPH_B = 0xE0E1, GLYPH_X = 0xE0E2, GLYPH_Y = 0xE0E3, GLYPH_ZL = 0xE0E6;

// ============================================================================
//  Renderizacao: perfis
// ============================================================================
static void renderProfiles() {
    drawAtmosphere();
    drawParticles(1.0f);

    drawText("Bem-vindo de volta ao Nintendo Switch", SCREEN_W / 2, 122, 44, WHITE, 1);
    drawText("Quem está usando este controle?", SCREEN_W / 2, 192, 24, rgba(215, 218, 232, 220), 1);
    drawText(clockText(), SCREEN_W - 48, 34, 26, WHITE, 2);

    int n = (int)gProfiles.size() + 1;
    const float spacing = 196;
    float total = (n - 1) * spacing;
    float startX = SCREEN_W / 2 - total / 2;
    if (total > 1000) startX = SCREEN_W / 2 - app.profileAnim * spacing;

    for (int i = 0; i < n; i++) {
        float x = startX + i * spacing;
        if (x < -120 || x > SCREEN_W + 120) continue;
        float f = clampf(1.0f - std::fabs(i - app.profileAnim), 0, 1);
        if (app.powerFocus) f *= 0.3f;
        bool sel = i == app.profileSel && !app.powerFocus;
        float r = lerpf(58, 74, f);
        float y = 374;
        if (sel) {
            glow(x, y, r * 3.6f, r * 3.6f, rgba(150, 180, 255, 70));
            float pulse = 0.5f + 0.5f * std::sin(gTime * 3.2f);
            strokeCircle(x, y, r + 8 + pulse * 2, 3.0f, rgba(255, 255, 255, (int)(170 + 85 * pulse)));
        }
        if (i == 0) {
            fillCircle(x, y, r, rgba(255, 255, 255, sel ? 60 : 30));
            strokeCircle(x, y, r, 1.5f, rgba(255, 255, 255, 90));
            fillCircle(x - r * 0.12f, y - r * 0.2f, r * 0.2f, WHITE);
            fillRounded({x - r * 0.48f, y + r * 0.08f, r * 0.72f, r * 0.36f}, r * 0.18f, WHITE);
            iconPlus(x + r * 0.42f, y - r * 0.12f, r * 0.16f, WHITE);
        } else {
            drawAvatar(gProfiles[i - 1], x, y, r, sel ? 1.0f : 0.72f);
            if (sel) iconPad(x, y - r - 42 + std::sin(gTime * 2.4f) * 3, WHITE);
        }
        std::string name = i == 0 ? "Adicionar Usuário" : ellipsize(gProfiles[i - 1].name, 20, false, 180);
        drawText(name, x, y + 96, sel ? 22 : 19, sel ? WHITE : rgba(200, 204, 220, 190), 1);
    }

    if (app.powerFocus) {
        fillCircle(SCREEN_W / 2, 640, 28, WHITE);
        iconPower(SCREEN_W / 2, 641, DARK);
        drawText("Energia", SCREEN_W / 2, 676, 18, WHITE, 1);
    } else {
        fillCircle(SCREEN_W / 2, 640, 28, rgba(255, 255, 255, 26));
        iconPower(SCREEN_W / 2, 641, rgba(255, 255, 255, 210));
    }
    drawHints({{GLYPH_A, "Entrar"}});
}

// ============================================================================
//  Renderizacao: home
// ============================================================================
static SDL_Texture* gVignette = nullptr;
static void createVignette() {
    const int VW = 320, VH = 180;
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, VW, VH, 32, SDL_PIXELFORMAT_RGBA32);
    if (!s) return;
    for (int y = 0; y < VH; y++) {
        Uint32* row = (Uint32*)((Uint8*)s->pixels + y * s->pitch);
        float ny = (float)y / (VH - 1);
        float aTop = ny < 0.375f ? (1.0f - ny / 0.375f) * 0.76f : 0.0f;
        float aBot = ny > 0.472f ? ((ny - 0.472f) / 0.528f) * 0.92f : 0.0f;
        for (int x = 0; x < VW; x++) {
            float nx = (float)x / (VW - 1);
            float aLeft = nx < 0.64f ? (1.0f - nx / 0.64f) * 0.86f : 0.0f;
            float a = 1.0f - (1.0f - aLeft) * (1.0f - aTop) * (1.0f - aBot);
            row[x] = SDL_MapRGBA(s->format, 3, 5, 12, (Uint8)clampf(a * 255.0f, 0, 255));
        }
    }
    gVignette = SDL_CreateTextureFromSurface(gRen, s);
    SDL_FreeSurface(s);
    if (gVignette) SDL_SetTextureBlendMode(gVignette, SDL_BLENDMODE_BLEND);
}

static void drawBgLayer(SDL_Texture* t, float alpha, float offset) {
    if (!t || alpha <= 0) return;
    int tw = 0, th = 0;
    if (!gWalls.getDims(t, tw, th)) {
        if (SDL_QueryTexture(t, nullptr, nullptr, &tw, &th) != 0 || tw <= 0 || th <= 0) return;
    }
    SDL_FRect uv = coverUVDims(tw, th, SCREEN_W, SCREEN_H);
    SDL_Rect src = {(int)(uv.x * tw), (int)(uv.y * th), std::max(1, (int)(uv.w * tw)), std::max(1, (int)(uv.h * th))};
    float drift = std::sin(gTime * 0.18f) * 8.0f;
    SDL_FRect dst = {-48 + offset + drift, -27, SCREEN_W + 96, SCREEN_H + 54};
    SDL_SetTextureAlphaMod(t, (Uint8)(clampf(alpha, 0, 1) * 255));
    SDL_SetTextureColorMod(t, 255, 255, 255);
    SDL_RenderCopyF(gRen, t, &src, &dst);
    SDL_SetTextureAlphaMod(t, 255);
}

static void renderBackground() {
    if (gTheme == 1) { drawAtmosphere(); return; }
    if (!app.bgCur || app.bgT < 1) drawAtmosphere();
    if (app.bgT < 1) drawBgLayer(app.bgPrev, 1.0f, app.parallax * 0.3f);
    drawBgLayer(app.bgCur, app.bgT, app.parallax);
    if (gTheme == 2) {
        // Vinheta suave apenas no topo e na base para manter o centro da arte bem visivel
        gradientQuad(0, 0, SCREEN_W, 130, rgba(4, 8, 12, 185), rgba(4, 8, 12, 185), rgba(4, 8, 12, 0), rgba(4, 8, 12, 0));
        gradientQuad(0, 420, SCREEN_W, 300, rgba(4, 8, 12, 0), rgba(4, 8, 12, 0), rgba(4, 8, 12, 232), rgba(4, 8, 12, 232));
        return;
    }
    if (gVignette) {
        SDL_RenderCopy(gRen, gVignette, nullptr, nullptr);
    } else {
        gradientQuad(0, 0, 820, SCREEN_H, rgba(4, 6, 14, 220), rgba(4, 6, 14, 0), rgba(4, 6, 14, 0), rgba(4, 6, 14, 220));
        gradientQuad(0, 0, SCREEN_W, 270, rgba(2, 3, 10, 195), rgba(2, 3, 10, 195), rgba(2, 3, 10, 0), rgba(2, 3, 10, 0));
        gradientQuad(0, 340, SCREEN_W, 380, rgba(2, 3, 10, 0), rgba(2, 3, 10, 0), rgba(2, 3, 10, 235), rgba(2, 3, 10, 235));
    }
}

static void renderTopBar() {
    float x = 64;
    for (int i = -1; i < 3; i++) {
        bool on = app.tab == i;
        drawText(TAB_NAMES[i + 1], x, 24, 27, on ? WHITE : rgba(200, 204, 218, 150), 0, on);
        x += textWidth(TAB_NAMES[i + 1], 27, on) + 40;
    }

    const float ix[3] = {1000, 1062, 1126};
    for (int i = 0; i < 3; i++) {
        bool f = app.focus == FOCUS_TOP && app.topSel == i;
        SDL_Color c = WHITE;
        if (f && i < 2) {
            fillCircle(ix[i], 42, 23, WHITE);
            c = DARK;
        }
        if (i == 0) iconSearch(ix[i], 42, c);
        else if (i == 1) iconGear(ix[i], 42, c);
        else {
            if (f) strokeCircle(ix[i], 42, 24, 3, WHITE);
            drawAvatar(gProfiles[app.activeProfile], ix[i], 42, 19);
            fillCircle(ix[i] + 14, 56, 7, rgba(12, 14, 24, 255));
            fillCircle(ix[i] + 14, 56, 5, rgba(60, 214, 110, 255));
        }
    }
    drawText(clockText(), SCREEN_W - 48, 27, 24, WHITE, 2);
    if (gPsmOk) {
        drawText(format("%u%%", cachedBatteryPct()), 950, 30, 20, WHITE, 2);
    }
}

// quadrado de um item (capa, ou desenho para itens sem imagem)
static void drawCard(const Item& g, SDL_FRect r, float rad, float alpha) {
    if (g.icon) {
        SDL_FRect uv = (g.iconW > 0 && g.iconH > 0) ? coverUVDims(g.iconW, g.iconH, 1, 1) : coverUV(g.icon, 1, 1);
        fillRounded(r, rad, rgba(255, 255, 255, (int)(255 * alpha)), g.icon, uv);
        return;
    }
    fillRounded(r, rad, rgba(50, 58, 90, (int)(255 * alpha)));
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2, u = r.w / 100;
    SDL_Color c = withAlpha(WHITE, alpha);
    if (g.kind == K_ALBUM) {
        strokeRounded({cx - 28 * u, cy - 21 * u, 56 * u, 42 * u}, 6 * u, 3.5f * u, c);
        fillCircle(cx + 12 * u, cy - 8 * u, 5 * u, c);
        line(cx - 22 * u, cy + 14 * u, cx - 7 * u, cy - 2 * u, 3.5f * u, c);
        line(cx - 7 * u, cy - 2 * u, cx + 9 * u, cy + 14 * u, 3.5f * u, c);
    } else if (g.kind == K_MUSIC) {
        fillCircle(cx - 13 * u, cy + 16 * u, 9 * u, c);
        fillCircle(cx + 20 * u, cy + 10 * u, 9 * u, c);
        line(cx - 6 * u, cy + 16 * u, cx - 6 * u, cy - 20 * u, 4 * u, c);
        line(cx + 27 * u, cy + 10 * u, cx + 27 * u, cy - 26 * u, 4 * u, c);
        line(cx - 6 * u, cy - 20 * u, cx + 27 * u, cy - 26 * u, 7 * u, c);
    } else if (g.kind == K_LIBRARY) {
        for (int k = 0; k < 6; k++)
            fillRounded({cx - 29 * u + (k % 3) * 21 * u, cy - 22 * u + (k / 3) * 21 * u, 17 * u, 17 * u}, 3 * u, c);
    } else if (g.kind == K_FOLDER) {
        fillRounded({cx - 30 * u, cy - 26 * u, 28 * u, 14 * u}, 3 * u, c);
        fillRounded({cx - 30 * u, cy - 18 * u, 60 * u, 36 * u}, 4 * u, c);
        drawText(g.name, cx, r.y + r.h - 30, 16, c, 1);
    } else {
        drawText(ellipsize(g.name, 14, false, (int)r.w - 10), cx, cy - 10, 14, c, 1);
    }
}

static const float SEL_CARD = 132;

static void renderCarousel() {
    const float anchor = 64, small = 94, big = SEL_CARD, gap = 12, top = 80;
    int n = (int)gView.size();
    auto weight = [&](int i) { return clampf(1.0f - std::fabs(i - app.gameAnim), 0, 1); };
    auto width = [&](int i) { return lerpf(small, big, weight(i)); };

    // posicao do item "animado" dentro da fila
    int base = std::max(0, std::min(n - 1, (int)std::floor(app.gameAnim)));
    float frac = app.gameAnim - base;
    float x = anchor - frac * (width(base) + gap);
    int first = base;
    while (first > 0 && x > -big) {
        first--;
        x -= width(first) + gap;
    }

    for (int i = first; i < n && x < SCREEN_W; i++) {
        float w = width(i), f = weight(i);
        float alpha = i < app.gameAnim ? clampf(1.0f - (app.gameAnim - i) * 1.4f, 0, 1) : 1.0f;
        if (alpha > 0.01f) {
            SDL_FRect r = {x, top, w, w};
            float rad = lerpf(15, 21, f);
            if (i == app.game && app.focus == FOCUS_GAMES) glowBorder(r, rad, f);
            else if (i == app.game) strokeRounded({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, rad + 3, 2, rgba(255, 255, 255, 130));
            drawCard(gItems[gView[i]], r, rad, alpha);
        }
        x += w + gap;
    }

    // etiqueta + nome (cacheado para nao recalcular ellipsize toda frame)
    const Item& g = *current();
    static u64 lastNameId = 0;
    static std::string lastNameEll;
    if (lastNameId != g.id) {
        lastNameId = g.id;
        lastNameEll = ellipsize(g.name, 22, false, 760);
    }
    float nx = anchor + big + 16;
    fillRounded({nx, 186, 42, 21}, 5, rgba(255, 255, 255, 240));
    drawText(g.kind == K_GAME ? "NSW" : g.kind == K_BREW ? "HB" : "APP", nx + 21, 187, 14, DARK, 1, true, false);
    drawText(lastNameEll, nx + 54, 182, 22, WHITE);
}

static void renderCard(SDL_FRect r, bool focused, const std::string& title) {
    if (focused) glowBorder(r, 16, 1.0f);
    fillRounded(r, 16, rgba(30, 36, 58, focused ? 225 : 175));
    strokeRounded(r, 16, 1.2f, rgba(255, 255, 255, 40));
    drawText(title, r.x + 20, r.y + 16, 20, WHITE, 0, true);
}

// tempo de jogo do item selecionado (consulta guardada em cache)
static std::string playTime(const Item& g) {
    static u64 last = 0;
    static u32 lastGen = 0;
    static std::string text;
    if (!gPdmOk || g.kind != K_GAME) return "";
    if (g.id == last && gPlayTimeGen == lastGen) return text;
    last = g.id;
    lastGen = gPlayTimeGen;
    text.clear();
    PdmPlayStatistics st;
    if (R_SUCCEEDED(pdmqryQueryPlayStatisticsByApplicationId(g.id, false, &st))) {
        u64 min = st.playtime / 60000000000ULL;
        if (min >= 60) text = format("%" PRIu64 " h jogadas", (uint64_t)(min / 60));
        else if (min > 0) text = format("%" PRIu64 " min jogados", (uint64_t)min);
    }
    return text;
}

static void drawFit(SDL_Texture* t, SDL_FRect box, int alpha) {
    int w = 1, h = 1;
    if (!gLogos.getDims(t, w, h)) SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
    if (w <= 0 || h <= 0) return;
    float z = std::min(box.w / w, box.h / h);
    SDL_FRect d = {box.x, box.y + box.h - h * z, w * z, h * z};
    SDL_SetTextureAlphaMod(t, alpha);
    SDL_RenderCopyF(gRen, t, nullptr, &d);
    SDL_SetTextureAlphaMod(t, 255);
}

static void renderDetails() {
    const Item& g = *current();
    float shift = -78 * app.cardsAnim;
    float in = clampf(app.selTime * 3.5f, 0.15f, 1);

    if (g.kind == K_LIBRARY) return;
    static u64 cachedId = 0;
    static std::string cachedTitle40, cachedPub16, cachedHex;
    if (cachedId != g.id) {
        cachedId = g.id;
        cachedTitle40 = ellipsize(g.name, 40, true, 620);
        cachedPub16 = ellipsize(g.publisher, 16, false, 380);
        cachedHex = g.kind == K_BREW ? std::string("Homebrew") : "Title ID: " + titleHex(g.id);
    }
    SDL_Texture* logo = nullptr;
    bool known = gLogos.get(g.id, logo);
    SDL_FRect box = {64, 330 + shift, 420, 150};
    if (logo) drawFit(logo, box, 255);
    else if (!known) drawText(cachedTitle40, box.x, box.y + 90, 40, WHITE, 0, true);
    else if (g.icon) {
        SDL_FRect uv = (g.iconW > 0 && g.iconH > 0) ? coverUVDims(g.iconW, g.iconH, 136, 136) : coverUV(g.icon, 136, 136);
        fillRounded({box.x, box.y + 14, 136, 136}, 18, rgba(255, 255, 255, (int)(255 * in)), g.icon, uv);
    }

    bool fp = app.focus == FOCUS_BUTTONS && app.buttonSel == 0;
    bool fm = app.focus == FOCUS_BUTTONS && app.buttonSel == 1;
    SDL_FRect play = {64, 504 + shift, 236, 60};
    if (fp) glowBorder(play, 30, 1.0f);
    fillRounded(play, 30, fp ? WHITE : rgba(255, 255, 255, 225));
    drawText(g.kind == K_GAME ? "Jogar" : "Abrir", play.x + play.w / 2, play.y + 14, 24, DARK, 1, true, false);

    SDL_FRect more = {320, 504 + shift, 60, 60};
    if (fm) glowBorder(more, 30, 1.0f);
    fillRounded(more, 30, fm ? WHITE : rgba(255, 255, 255, 50));
    for (int i = -1; i <= 1; i++) fillCircle(more.x + 30 + i * 12, more.y + 30, 3.5f, fm ? DARK : WHITE);

    float cy = 626 - 108 * app.cardsAnim;
    SDL_FRect c1 = {64, cy, 420, 150};
    SDL_FRect c2 = {508, cy, 420, 150};
    renderCard(c1, app.focus == FOCUS_CARDS && app.cardSel == 0, "Sua atividade");
    std::string pt = app.selTime > 0.25f ? playTime(g) : "";
    drawText(!pt.empty() ? pt : std::string("Sem registro"), c1.x + 20, c1.y + 54, 18, rgba(220, 224, 240, 230));
    drawText(cachedPub16, c1.x + 20, c1.y + 82, 16, rgba(180, 188, 210, 220));
    drawText(cachedHex, c1.x + 20, c1.y + 108, 16, rgba(180, 188, 210, 220));

    renderCard(c2, app.focus == FOCUS_CARDS && app.cardSel == 1, "Galeria & Capturas");
    if (app.bgCur) {
        SDL_FRect th = {c2.x + 20, c2.y + 50, 164, 86};
        int bw = 0, bh = 0;
        SDL_FRect uv = gWalls.getDims(app.bgCur, bw, bh) ? coverUVDims(bw, bh, th.w, th.h) : coverUV(app.bgCur, th.w, th.h);
        fillRounded(th, 10, WHITE, app.bgCur, uv);
    }
    drawText("Abrir o Álbum", c2.x + 204, c2.y + 80, 17, rgba(200, 206, 226, 230));
}

static void shade(int a);

static void renderGrid() {
    if (gTheme != 1) {
        gradientQuad(0, 0, SCREEN_W, SCREEN_H, rgba(12, 14, 24, 255), rgba(8, 10, 18, 255), rgba(4, 5, 11, 255), rgba(8, 9, 16, 255));
    } else {
        shade(60);
    }
    drawText(app.tab == 1 ? "Mídia" : app.tab == 2 ? "Homebrews" : "Biblioteca de Jogos", 140, 30, 30, WHITE);
    drawText(format("Todos: %d", (int)gView.size()), 1140, 40, 19, rgba(200, 204, 220, 255), 2);
    int n = (int)gView.size(), first = app.game / 18 * 18;
    float x0 = 140, y0 = 92 + 40 * (1 - app.enter), step = 170;
    for (int i = first; i < n && i < first + 18; i++) {
        if (i == app.game) continue;
        SDL_FRect r = {x0 + (i - first) % 6 * step, y0 + (i - first) / 6 * step, 150, 150};
        drawCard(gItems[gView[i]], r, gTheme == 1 ? 4 : 18, app.enter);
    }
    SDL_FRect h = {x0 + app.hx * step - 6, y0 + app.hy * step - 6, 162, 162};
    glowBorder(h, gTheme == 1 ? 6 : 22, 1.0f);
    drawCard(*current(), h, gTheme == 1 ? 6 : 22, 1.0f);
    static u64 lastGridId = 0;
    static std::string lastGridName;
    if (lastGridId != current()->id) {
        lastGridId = current()->id;
        lastGridName = ellipsize(current()->name, 26, true, 900);
    }
    drawText(lastGridName, SCREEN_W / 2, 620, 26, WHITE, 1, true);
    drawHints({{GLYPH_A, "Abrir"}, {GLYPH_X, "Opções"}, {GLYPH_ZL, "Discord"}, {GLYPH_Y, "Voltar"}});
}

static void renderTopPS4() {
    const char* names[7] = {"Buscar", "Álbum", "Controles", "Rede", "Usuário", "Configurações", "Energia"};
    gradientQuad(0, 0, SCREEN_W, 92, rgba(0, 0, 0, 70), rgba(0, 0, 0, 70), rgba(0, 0, 0, 30), rgba(0, 0, 0, 30));
    for (int i = 0; i < 7; i++) {
        float x = 340 + i * 100.0f, y = 38;
        bool f = app.focus == FOCUS_TOP && app.topSel == i;
        if (f) {
            fillRounded({x - 34, y - 30, 68, 60}, 3, rgba(255, 255, 255, 50));
            drawText(names[i], x, 70, 17, WHITE, 1);
        }
        if (i == 0) iconSearch(x, y, WHITE);
        else if (i == 1) {
            strokeRounded({x - 14, y - 11, 28, 22}, 3, 2.5f, WHITE);
            line(x - 9, y + 6, x, y - 3, 2.5f, WHITE);
            line(x, y - 3, x + 9, y + 6, 2.5f, WHITE);
        } else if (i == 2) iconPad(x, y, WHITE);
        else if (i == 3) {
            for (int k = 0; k < 4; k++) fillRounded({x - 14 + k * 8.0f, y + 8 - k * 6.0f, 5, 4 + k * 6.0f}, 1, WHITE);
        } else if (i == 4) drawAvatar(gProfiles[app.activeProfile], x, y, 18);
        else if (i == 5) iconGear(x, y, WHITE);
        else iconPower(x, y, WHITE);
    }
    static std::string rawPname, ellPname;
    if (rawPname != gProfiles[app.activeProfile].name) {
        rawPname = gProfiles[app.activeProfile].name;
        ellPname = ellipsize(rawPname, 18, false, 220);
    }
    drawText(ellPname, 48, 28, 18, WHITE);
    drawText(clockText(), SCREEN_W - 48, 28, 22, WHITE, 2);
    if (gPsmOk) {
        drawText(format("%u%%", cachedBatteryPct()), SCREEN_W - 126, 30, 19, WHITE, 2);
    }
}

static void renderClassic() {
    const float anchor = 150, small = 150, big = 236, gap = 6, top = 136;
    int n = (int)gView.size();
    float slide = 220 * (1 - app.enter);
    if (app.tab >= 0) drawText(TAB_NAMES[app.tab + 1], anchor, 102, 22, WHITE);
    for (int i = 0; i < n; i++) {
        float d = i - app.gameAnim;
        float w = lerpf(small, big, clampf(1 - std::fabs(d), 0, 1));
        float x = anchor + slide + d * (small + gap) + clampf(d, 0, 1) * (big - small);
        if (x + w < 0 || x > SCREEN_W) continue;
        drawCard(gItems[gView[i]], {x, top, w, w}, 3, app.enter);
        if (i != app.game) continue;
        fillRounded({x, top + w, w, 44}, 2, rgba(0, 0, 0, 110));
        drawText(current()->kind == K_GAME ? "Iniciar" : "Abrir", x + w / 2, top + w + 9, 21, WHITE, 1);
        if (app.focus == FOCUS_GAMES) glowBorder({x, top, w, w + 44}, 3, 1.0f);
    }
    const Item& g = *current();
    float in = clampf(app.selTime * 3.5f, 0.0f, 1.0f);
    drawText(ellipsize(g.name, 30, false, 800), anchor + big + 20, top + big + 6, 30, withAlpha(WHITE, in));
    float py = 446 + 30 * (1 - in);
    drawText("Novidades", anchor, py, 22, WHITE);
    fillRounded({anchor, py + 36, 900, 176}, 3, rgba(255, 255, 255, (int)(34 * in)));
    drawCard(g, {anchor + 14, py + 50, 148, 148}, 3, in);
    float tx = anchor + 186;
    drawText(ellipsize(g.name, 22, true, 690), tx, py + 56, 22, withAlpha(WHITE, in), 0, true);
    std::string info = g.kind >= K_FOLDER ? "Coleção" : g.publisher + (g.version.empty() ? "" : "  •  v" + g.version);
    drawText(ellipsize(info, 19, false, 690), tx, py + 100, 19, withAlpha(WHITE, in * 0.85f));
    if (app.selTime > 0.25f) {
        std::string pt = playTime(g);
        if (!pt.empty()) drawText(pt, tx, py + 138, 19, withAlpha(WHITE, in * 0.85f));
    }
    drawHints({{GLYPH_A, "Selecionar"}, {GLYPH_X, "Opções"}, {GLYPH_ZL, "Discord"}, {GLYPH_Y, "Grade"}});
}

// Tempo total acumulado de todos os jogos instalados (em cache)
static std::string totalPlayTimeStr() {
    static u32 lastGen = 0xFFFFFFFFU;
    static size_t lastCount = 0;
    static std::string cached = "0 h jogadas";
    if (!gPdmOk) return "Nintendo Switch";
    if (lastGen == gPlayTimeGen && lastCount == gItems.size()) return cached;
    lastGen = gPlayTimeGen;
    lastCount = gItems.size();
    u64 totalMin = 0;
    for (const Item& it : gItems) {
        if (it.kind != K_GAME || it.id == 0) continue;
        PdmPlayStatistics st;
        if (R_SUCCEEDED(pdmqryQueryPlayStatisticsByApplicationId(it.id, false, &st)))
            totalMin += st.playtime / 60000000000ULL;
    }
    if (totalMin >= 60) cached = format("%" PRIu64 " h jogadas", (uint64_t)(totalMin / 60));
    else if (totalMin > 0) cached = format("%" PRIu64 " min jogados", (uint64_t)totalMin);
    else cached = "Sem horas registradas";
    return cached;
}

static std::vector<std::string> wrapTextLines(const std::string& text, int size, bool bold, int maxW) {
    std::vector<std::string> lines;
    std::string cur;
    size_t i = 0, n = text.size();
    auto pushWord = [&](const std::string& word) {
        if (word.empty()) return;
        std::string cand = cur.empty() ? word : (cur + " " + word);
        if (textWidth(cand, size, bold) <= maxW) {
            cur = cand;
            return;
        }
        if (!cur.empty()) { lines.push_back(cur); cur.clear(); }
        if (textWidth(word, size, bold) <= maxW) {
            cur = word;
            return;
        }
        // palavra maior que a largura maxima: quebra respeitando UTF-8
        std::string chunk;
        for (size_t k = 0; k < word.size();) {
            size_t clen = 1;
            unsigned char ch = (unsigned char)word[k];
            if ((ch & 0xE0) == 0xC0) clen = 2;
            else if ((ch & 0xF0) == 0xE0) clen = 3;
            else if ((ch & 0xF8) == 0xF0) clen = 4;
            if (k + clen > word.size()) clen = word.size() - k;
            std::string next = chunk + word.substr(k, clen);
            if (!chunk.empty() && textWidth(next, size, bold) > maxW) {
                lines.push_back(chunk);
                chunk = word.substr(k, clen);
            } else {
                chunk = next;
            }
            k += clen;
        }
        if (!chunk.empty()) cur = chunk;
    };
    while (i < n) {
        if (text[i] == '\n') {
            lines.push_back(cur);
            cur.clear();
            i++;
            continue;
        }
        while (i < n && text[i] == ' ') i++;
        if (i >= n || text[i] == '\n') continue;
        size_t j = i;
        while (j < n && text[j] != ' ' && text[j] != '\n') j++;
        pushWord(text.substr(i, j - i));
        i = j;
    }
    if (!cur.empty() || lines.empty()) lines.push_back(cur);
    return lines;
}

static void renderModernTop() {
    // Topo esquerdo: avatar circular + nome + badge NSW + horas totais
    drawAvatar(gProfiles[app.activeProfile], 72, 46, 21);
    static std::string rawModName, ellModName;
    static float modNameW = 0;
    if (rawModName != gProfiles[app.activeProfile].name) {
        rawModName = gProfiles[app.activeProfile].name;
        ellModName = ellipsize(rawModName, 19, true, 185);
        modNameW = (float)textWidth(ellModName, 19, true);
    }
    drawText(ellModName, 106, 24, 19, WHITE, 0, true, false);
    fillRounded({114 + modNameW, 27, 46, 18}, 4, rgba(242, 246, 250, 238));
    drawText("NSW", 137 + modNameW, 27, 13, rgba(16, 24, 30, 255), 1, true, false);
    drawText(totalPlayTimeStr(), 106, 48, 15, rgba(215, 226, 232, 225), 0, false, false);

    // Centro superior: 5 icones circulares translucidos (42x42px)
    const char* labels[5] = {"Biblioteca", "Homebrews", "Álbum", "Buscar", "Configurações"};
    const float gap = 60.0f;
    const float startX = SCREEN_W * 0.5f - gap * 2.0f;
    const float cy = 46.0f;
    for (int i = 0; i < 5; i++) {
        float cx = startX + i * gap;
        bool f = (app.focus == FOCUS_TOP && app.topSel == i);
        fillCircle(cx, cy, 21.0f, f ? rgba(255, 255, 255, 240) : rgba(20, 26, 34, 148));
        strokeCircle(cx, cy, 21.0f, f ? 2.2f : 1.0f, f ? rgba(16, 230, 175, 255) : rgba(255, 255, 255, 58));
        SDL_Color ic = f ? rgba(14, 22, 28, 255) : WHITE;
        if (i == 0) iconLibraryGrid(cx, cy, ic);
        else if (i == 1) iconHomebrew(cx, cy, ic);
        else if (i == 2) iconAlbumPic(cx, cy, ic);
        else if (i == 3) iconSearch(cx, cy, ic);
        else iconGear(cx, cy, ic);
        if (f) drawText(labels[i], cx, cy + 28.0f, 14, rgba(232, 246, 240, 245), 1, true, false);
    }

    // Topo direito: Discord, Wi-Fi, Bateria % e Relogio
    iconDiscord(1018, 46, gDiscord.connected ? rgba(114, 137, 255, 255) : rgba(220, 228, 236, 170));
    iconWifi(1062, 46, rgba(232, 240, 246, 235));
    if (gPsmOk) drawText(format("%u%%", cachedBatteryPct()), 1140, 35, 19, WHITE, 2, false, false);
    drawText(clockText(), SCREEN_W - 44, 32, 23, WHITE, 2, true, false);
}

static void renderModern() {
    float pulse = 0.5f + 0.5f * std::sin(gTime * 3.4f);
    SDL_Color accent = rgba((int)lerpf(18, 0, pulse), (int)lerpf(210, 238, pulse), (int)lerpf(128, 198, pulse), 255);

    // Fileira principal de jogos (card selecionado 176x176 a esquerda + cards 116x116 a direita)
    const float selX = 56.0f, selY = 376.0f, selSz = 176.0f;
    const float smSz = 116.0f, smY = selY + selSz - smSz, gap = 14.0f;
    int n = (int)gView.size();
    bool gamesFocus = (app.focus == FOCUS_GAMES);

    // Desenha os proximos cards a direita
    float rx = selX + selSz + 18.0f;
    for (int offset = 1; app.game + offset < n && rx < SCREEN_W - 20.0f; offset++) {
        SDL_FRect r = {rx, smY, smSz, smSz};
        fillRounded({r.x - 1, r.y - 1, r.w + 2, r.h + 2}, 10.0f, rgba(255, 255, 255, 28));
        drawCard(gItems[gView[app.game + offset]], r, 9.0f, app.enter);
        rx += smSz + gap;
    }

    // Card selecionado grande (176x176, cantos 10px) com borda luminosa pulsante verde-esmeralda/ciano
    if (n > 0) {
        const Item& g = *current();
        SDL_FRect sr = {selX, selY, selSz, selSz};
        if (gamesFocus) {
            glow(sr.x + sr.w * 0.5f, sr.y + sr.h * 0.5f, sr.w * 1.45f, sr.h * 1.45f, withAlpha(accent, 0.24f + 0.14f * pulse));
            strokeRounded({sr.x - 4, sr.y - 4, sr.w + 8, sr.h + 8}, 13.0f, 3.2f, accent);
        } else {
            strokeRounded({sr.x - 2, sr.y - 2, sr.w + 4, sr.h + 4}, 12.0f, 1.5f, rgba(255, 255, 255, 110));
        }
        drawCard(g, sr, 10.0f, 1.0f);
        // Barra inferior com nome completo do jogo dentro do card selecionado (cacheado)
        static u64 cachedModId = 0;
        static std::vector<std::string> nmLines;
        if (cachedModId != g.id) {
            cachedModId = g.id;
            nmLines = wrapTextLines(g.name, 16, true, (int)selSz - 18);
            if (nmLines.size() > 2) {
                nmLines.resize(2);
                nmLines[1] = ellipsize(nmLines[1], 16, true, (int)selSz - 22);
            }
        }
        float barH = nmLines.size() > 1 ? 48.0f : 34.0f;
        fillRounded({sr.x, sr.y + sr.h - barH, sr.w, barH}, 8.0f, rgba(10, 14, 18, 224));
        float ty = sr.y + sr.h - barH + 8.0f;
        for (const auto& ln : nmLines) {
            drawText(ln, sr.x + 10.0f, ty, 16, WHITE, 0, true, false);
            ty += 19.0f;
        }
    }

    // 4 blocos de atalho na base (280x110px, 100% Nintendo Switch)
    const char* tileTitles[4] = {
        "Biblioteca de Jogos",
        "Personalizar Tema",
        "Atalhos & Homebrews",
        "Controles & Discord"
    };
    const char* tileSubs[4] = {
        "Todos os títulos instalados",
        "Aparência e papel de parede",
        "Aplicativos e utilitários",
        "Joy-Cons e chat integrado"
    };
    const SDL_Color tileCols[4] = {
        rgba(18, 52, 68, 208),
        rgba(20, 62, 56, 208),
        rgba(26, 42, 68, 208),
        rgba(18, 26, 36, 222)
    };
    const float tw = 280.0f, th = 110.0f, tGap = 16.0f;
    const float totalW = 4.0f * tw + 3.0f * tGap;
    const float tx0 = (SCREEN_W - totalW) * 0.5f;
    const float ty0 = 580.0f;
    for (int i = 0; i < 4; i++) {
        bool f = (app.focus == FOCUS_CARDS && app.cardSel == i);
        SDL_FRect tr = {tx0 + i * (tw + tGap), ty0 - (f ? 3.0f : 0.0f), tw, th};
        if (f) strokeRounded({tr.x - 3, tr.y - 3, tr.w + 6, tr.h + 6}, 13.0f, 3.0f, accent);
        fillRounded(tr, 10.0f, tileCols[i]);
        strokeRounded(tr, 10.0f, 1.0f, rgba(255, 255, 255, f ? 110 : 42));
        // icone sutil no canto superior direito do bloco
        float ix = tr.x + tr.w - 30.0f, iy = tr.y + 30.0f;
        SDL_Color ic = rgba(235, 248, 245, f ? 255 : 210);
        if (i == 0) iconLibraryGrid(ix, iy, ic);
        else if (i == 1) iconCube(ix, iy, ic);
        else if (i == 2) iconHomebrew(ix, iy, ic);
        else iconDiscord(ix, iy, gDiscord.connected ? rgba(114, 137, 255, 255) : ic);
        drawText(tileTitles[i], tr.x + 16.0f, tr.y + 52.0f, 19, WHITE, 0, true, false);
        drawText(tileSubs[i], tr.x + 16.0f, tr.y + 79.0f, 14, rgba(205, 220, 228, 210), 0, false, false);
    }
}

static void renderHome() {
    if (!app.grid || gTheme == 1) {
        renderBackground();
        drawParticles(0.25f);
    }
    if (!app.grid) {
        if (gTheme == 1) renderTopPS4();
        else renderTopBar();
    }
    if (!current()) {
        drawText(std::string("Nada na aba ") + TAB_NAMES[app.tab + 1], SCREEN_W / 2, 320, 30, WHITE, 1);
        drawText("Use as opções de um item para movê-lo para cá", SCREEN_W / 2, 370, 20, rgba(200, 206, 226, 230), 1);
    } else if (app.grid) {
        renderGrid();
    } else if (gTheme == 1) {
        renderClassic();
    } else {
        renderCarousel();
        renderDetails();
        drawHints({{GLYPH_A, "Selecionar"}, {GLYPH_X, "Opções"}, {GLYPH_ZL, "Discord"}, {GLYPH_Y, "Grade"}});
    }
    if (gIsQlaunch && gHasRunningApp && !app.grid) {
        float pulse = 0.65f + 0.35f * std::sin(gTime * 3.2f);
        SDL_FRect bar = {SCREEN_W / 2.0f - 335.0f, 78.0f, 670.0f, 40.0f};
        fillRounded(bar, 20.0f, rgba(10, 16, 22, 222));
        strokeRounded(bar, 20.0f, 1.4f, rgba(52, 224, 162, (int)(175 * pulse)));
        fillCircle(bar.x + 22.0f, bar.y + 20.0f, 5.5f, rgba(52, 224, 162, 255));
        std::string runLabel = "Jogo em execução: " + ellipsize(gRunningAppName, 17, true, 260);
        drawText(runLabel, bar.x + 38.0f, bar.y + 10.0f, 17, WHITE, 0, true, false);
        drawText("A: Retomar   |   X: Fechar jogo", bar.x + bar.w - 20.0f, bar.y + 11.0f, 16, rgba(190, 238, 220, 240), 2, false, false);
    }
}

// ============================================================================
//  Sobreposicoes
// ============================================================================
static void shade(int a) {
    if (a <= 0) return;
    SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(gRen, 0, 0, 0, (Uint8)clampf((float)a, 0, 255));
    SDL_RenderFillRect(gRen, nullptr);
}

static void renderDiscordAccounts() {
    shade(200);
    const int n = (int)gDiscord.accounts.size(), total = n + 3;
    drawText("Contas do Discord", SCREEN_W / 2, 70, 30, WHITE, 1, true);
    const int first = std::max(0, gDiscord.accountSel - 7);
    for (int i = first; i < total && i < first + 8; i++) {
        std::string label = i < n ? gDiscord.accounts[i].name + (gDiscord.accounts[i].token == gDiscord.token ? "  (atual)" : "")
                          : i == n ? "Adicionar conta por QR Code"
                          : i == n + 1 ? "Adicionar conta por token" : "Sair da conta atual";
        SDL_FRect r = {340, 132.0f + (i - first) * 60.0f, 600, 50};
        fillRounded(r, 12, i == gDiscord.accountSel ? rgba(88, 101, 242, 255) : rgba(255, 255, 255, 30));
        drawText(ellipsize(label, 21, false, 550), r.x + 24, r.y + 13, 21, WHITE, 0, false, false);
    }
    drawHints({{GLYPH_A, "Selecionar"}, {GLYPH_B, "Voltar"}});
}

static void renderPicker() {
    shade(240);
    drawText(app.artLogo ? "Escolha o logo" : app.artHero ? "Escolha o fundo" : "Escolha a capa", 64, 36, 32, WHITE, 0, true);
    if (app.artItem >= 0 && app.artItem < (int)gItems.size())
        drawText(ellipsize(gItems[app.artItem].name, 20, false, 800), 64, 84, 20, rgba(190, 198, 220, 230));
    if (app.artEmpty) {
        drawText(app.artPage > 0 ? "Não há mais imagens" : "Este jogo não tem imagem", SCREEN_W / 2, 270, 34, WHITE, 1, true);
        drawText(ellipsize("Busca: " + app.artTerm, 20, false, 900), SCREEN_W / 2, 330, 20, rgba(190, 198, 220, 230), 1);
        drawText("Mude o nome para encontrar mais opções.", SCREEN_W / 2, 364, 20, rgba(190, 198, 220, 230), 1);
        drawHints({{GLYPH_A, "Mudar nome"}, {GLYPH_Y, "Capa/Fundo/Logo"}, {GLYPH_B, "Voltar"}});
        return;
    }
    if (app.artOnline && app.artGameId.empty() && !app.artGames.empty()) {
        drawText("Qual é o jogo certo?", 64, 132, 24, WHITE, 0, true);
        const int first = std::max(0, app.artGameSel - 6);
        for (int i = first; i < (int)app.artGames.size() && i < first + 7; i++) {
            SDL_FRect r = {64, 178.0f + (i - first) * 62.0f, SCREEN_W - 128.0f, 52};
            fillRounded(r, 12, i == app.artGameSel ? rgba(255, 255, 255, 235) : rgba(255, 255, 255, 26));
            drawText(ellipsize(app.artGames[i].second, 22, false, 1080), r.x + 22, r.y + 13, 22,
                     i == app.artGameSel ? DARK : WHITE, 0, false, false);
        }
        drawHints({{GLYPH_A, "Escolher"}, {GLYPH_X, "Buscar outro nome"}, {GLYPH_B, "Voltar"}});
        return;
    }
    if (app.artOnline) drawText(format("Página %d  (L / R)", app.artPage + 1), SCREEN_W - 64, 84, 20, rgba(190, 198, 220, 230), 2);
    int n = (int)app.art.size(), wide = app.artHero || app.artLogo, cols = wide ? 2 : 5, rows = wide ? 3 : 2;
    float cw = wide ? 560.0f : 208.0f, ch = wide ? 156.0f : 208.0f, gap = 28;
    float x0 = (SCREEN_W - cols * cw - (cols - 1) * gap) / 2, y0 = 134;
    int firstRow = std::max(0, app.artSel / cols - rows + 1);
    for (int i = firstRow * cols; i < n && i < (firstRow + rows) * cols; i++) {
        ArtChoice& a = app.art[i];
        if (!a.tex && a.surf) {
            a.tex = textureFromSurface(a.surf);
            SDL_FreeSurface(a.surf);
            a.surf = nullptr;
        }
        SDL_FRect r = {x0 + (i % cols) * (cw + gap), y0 + (i / cols - firstRow) * (ch + gap), cw, ch};
        if (i == app.artSel) glowBorder(r, 16, 1.0f);
        if (a.tex && app.artLogo) drawFit(a.tex, r, 255);
        else if (a.tex) fillRounded(r, 16, WHITE, a.tex, coverUV(a.tex, cw, ch));
    }
    drawHints({{GLYPH_A, "Aplicar"}, {GLYPH_X, "Buscar outro nome"}, {GLYPH_Y, "Capa/Fundo/Logo"}, {GLYPH_B, "Voltar"}});
}

static void renderOverlays() {
    if (app.albumPos >= 0) {
        shade(255);
        if (app.albumTex) SDL_RenderCopy(gRen, app.albumTex, nullptr, nullptr);
        drawText(format("%d / %d", app.albumPos + 1, (int)app.album.size()), 40, 678, 18, WHITE);
        drawHints({{GLYPH_B, "Voltar"}});
    }
    if (app.discordOpen && gDiscord.accountsOpen) renderDiscordAccounts();
    if (app.picker) renderPicker();
    if (gJob.busy()) {
        shade(150);
        for (int i = 0; i < 10; i++) {
            float a = gTime * 4 + i * PI_F / 5;
            fillCircle(SCREEN_W / 2 + std::cos(a) * 30, 340 + std::sin(a) * 30, 2.0f + i * 0.4f, rgba(255, 255, 255, 80 + i * 17));
        }
        drawText(gJob.apply ? "Salvando imagem..." : "Buscando no SteamGridDB...", SCREEN_W / 2, 400, 22, WHITE, 1);
        drawHints({{GLYPH_B, "Cancelar"}});
    }
    if (app.menu.open && app.menu.full && gTheme == 1) {
        drawAtmosphere();
        const Menu& m = app.menu;
        iconGear(108, 66, WHITE);
        drawText(m.title, 140, 48, 32, WHITE);
        line(64, 108, SCREEN_W - 64, 108, 1.5f, rgba(255, 255, 255, 120));
        float infoY = 122.0f;
        for (const auto& s : m.info) {
            drawText(ellipsize(s, 18, false, 1040), 160, infoY, 18, rgba(215, 222, 240, 225));
            infoY += 28.0f;
        }
        float listTop = m.info.empty() ? 124.0f : infoY + 12.0f;
        int visible = m.info.empty() ? 9 : std::max(4, (int)((650.0f - listTop) / 60.0f));
        int first = std::max(0, m.sel - visible + 1);
        for (int i = first; i < (int)m.items.size() && i < first + visible; i++) {
            SDL_FRect r = {160, listTop + (i - first) * 60.0f, 960, 56};
            if (i == m.sel) {
                fillRounded(r, 2, rgba(255, 255, 255, 40));
                glowBorder(r, 2, 0.8f);
            }
            strokeRounded({r.x + 18, r.y + 14, 28, 28}, 4, 2, WHITE);
            drawText(ellipsize(m.items[i].label, 21, false, m.items[i].slider >= 0 ? 600 : 860), r.x + 68, r.y + 14, 21, WHITE);
            if (m.items[i].slider >= 0) {
                float sx = r.x + r.w - 230.0f, sw = 196.0f, sy = r.y + 24.0f;
                fillRounded({sx, sy, sw, 8}, 4, rgba(255, 255, 255, 65));
                fillRounded({sx, sy, sw * clampf(m.items[i].slider / 100.0f, 0.0f, 1.0f), 8}, 4, rgba(90, 200, 255, 255));
                fillCircle(sx + sw * clampf(m.items[i].slider / 100.0f, 0.0f, 1.0f), sy + 4, 8, WHITE);
            }
            line(r.x + 68, r.y + 57, r.x + r.w, r.y + 57, 1.0f, rgba(255, 255, 255, 45));
        }
        drawHints({{GLYPH_A, "Selecionar"}, {GLYPH_B, "Voltar"}});
    } else if (app.menu.open && app.menu.full) {
        // Tema PS5 — fiel ao layout, cores, feixe champagne e foco deslizante
        gradientQuad(0, 0, SCREEN_W, SCREEN_H,
                     rgba(16, 17, 29, 255), rgba(10, 12, 24, 255),
                     rgba(6, 7, 15, 255), rgba(12, 11, 18, 255));
        float breathe = 0.90f + 0.10f * std::sin(gTime * 0.65f);
        for (int i = 0; i < 3; i++) {
            float spread = 95.0f + i * 75.0f;
            SDL_Color c0 = rgba(232, 198, 170, (int)((34 - i * 8) * breathe));
            SDL_Color c1 = rgba(210, 176, 150, 0);
            SDL_Vertex v[3] = {
                {{345.0f, -35.0f}, c0, {0, 0}},
                {{720.0f + spread, 500.0f - spread * 0.3f}, c1, {0, 0}},
                {{190.0f - spread * 0.5f, 540.0f + spread * 0.3f}, c1, {0, 0}}
            };
            SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_ADD);
            SDL_RenderGeometry(gRen, nullptr, v, 3, nullptr, 0);
        }
        SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
        glow(370, 10, 560, 290, rgba(226, 190, 162, (int)(72 * breathe)));
        glow(130, 710, 620, 320, rgba(168, 146, 134, (int)(44 * breathe)));

        const Menu& m = app.menu;
        float e = clampf(app.settingsEnter, 0.0f, 1.0f);
        float slideY = 18.0f * (1.0f - e);

        drawText(m.title, 104, 42 + slideY * 0.5f, 34, withAlpha(WHITE, e), 0, false, false);

        float infoY = 96.0f + slideY * 0.6f;
        for (const auto& s : m.info) {
            drawText(ellipsize(s, 17, false, 980), 104, infoY, 17, rgba(216, 206, 196, (int)(225 * e)), 0, false, false);
            infoY += 26.0f;
        }

        const float listX = 200.0f, listW = 880.0f;
        const float listY = (m.info.empty() ? 140.0f : std::max(148.0f, infoY + 14.0f)) + slideY;
        const float rowH = 68.0f;
        const int visible = 6;
        int total = (int)m.items.size();
        int first = std::max(0, m.sel - (visible - 2));
        if (first + visible > total) first = std::max(0, total - visible);
        int count = std::min(visible, total - first);

        float fy = listY + app.settingsAnim * rowH;
        SDL_FRect focusRect = {listX, fy, listW, rowH};
        fillRounded(focusRect, 3.0f, rgba(255, 255, 255, (int)(11 * e)));
        gradientQuad(listX + 24, fy + rowH - 22, listW - 48, 22,
                     rgba(225, 194, 168, 0), rgba(225, 194, 168, 0),
                     rgba(225, 194, 168, (int)(26 * e)), rgba(225, 194, 168, (int)(26 * e)));
        strokeRounded(focusRect, 3.0f, 1.5f, rgba(235, 238, 248, (int)(215 * e)));

        auto drawSettingIcon = [&](Action act, float ix, float iy, SDL_Color c) {
            switch (act) {
                case ACT_SFX: case ACT_VOLUME: iconSpeaker(ix, iy, c, !gAudio.sfxOn && act == ACT_SFX); break;
                case ACT_MUSIC: case ACT_MUSIC_VOL: iconMusicNote(ix, iy, c); break;
                case ACT_THEME: case ACT_COLOR: case ACT_SYS_THEME: case ACT_SET_LAUNCHER: case ACT_TV_RES: iconCube(ix, iy, c); break;
                case ACT_BRIGHTNESS: case ACT_AUTOBRIGHT: case ACT_SET_DISPLAY: iconSun(ix, iy, c); break;
                case ACT_CONTROLLERS: case ACT_VIBRATION: iconSmallPad(ix, iy, c); break;
                case ACT_NET: case ACT_SET_NET: case ACT_AIRPLANE: case ACT_WIFI_MANUAL: case ACT_WIFI_APPLET: iconWifi(ix, iy, c); break;
                case ACT_SET_BT: case ACT_BT_TOGGLE: case ACT_BT_PROBE: iconBluetooth(ix, iy, c); break;
                case ACT_DISCORD: iconDiscord(ix, iy, c); break;
                case ACT_MII: case ACT_NEWUSER: case ACT_PROFILES: case ACT_SET_USERS: case ACT_USER_DETAIL: case ACT_USER_USE: case ACT_USER_NICK: case ACT_USER_ICON: iconUserBadge(ix, iy, c); break;
                case ACT_POWER: case ACT_EXIT: case ACT_SET_SYS: case ACT_SLEEP: case ACT_REBOOT_ASK: case ACT_PAYLOAD_ASK: case ACT_SHUTDOWN_ASK: case ACT_QHOME_ASK: iconPower(ix, iy, c); break;
                case ACT_KEY: iconKey(ix, iy, c); break;
                case ACT_SET_DATA: case ACT_SET_DATA_APP: case ACT_CLEAR_CACHE: case ACT_UNHIDE_ALL: iconStorage(ix, iy, c); break;
                case ACT_APP_DEL_ASK: case ACT_SAVE_DEL_ASK1: iconTrash(ix, iy, c); break;
                case ACT_CLOSE: case ACT_BACK_SET: iconBook(ix, iy, c); break;
                default: iconGear(ix, iy, c); break;
            }
        };

        for (int idx = 0; idx < count; idx++) {
            int i = first + idx;
            bool sel = (i == m.sel);
            float ry = listY + idx * rowH;
            SDL_Color ic = rgba(255, 255, 255, (int)((sel ? 255 : 225) * e));
            drawSettingIcon(m.items[i].action, listX + 30.0f, ry + rowH * 0.5f, ic);
            int maxTxtW = m.items[i].slider >= 0 ? 540 : 780;
            drawText(ellipsize(m.items[i].label, 21, false, maxTxtW), listX + 64.0f, ry + 20.0f, 21,
                     rgba(255, 255, 255, (int)((sel ? 255 : 230) * e)), 0, false, false);
            if (m.items[i].slider >= 0) {
                float sx = listX + listW - 238.0f, sw = 204.0f, sy = ry + rowH * 0.5f - 4.0f;
                fillRounded({sx, sy, sw, 8}, 4, rgba(255, 255, 255, (int)(55 * e)));
                fillRounded({sx, sy, sw * clampf(m.items[i].slider / 100.0f, 0.0f, 1.0f), 8}, 4, rgba(232, 198, 170, (int)(245 * e)));
                fillCircle(sx + sw * clampf(m.items[i].slider / 100.0f, 0.0f, 1.0f), sy + 4, 8.5f, withAlpha(WHITE, e));
            }
            if (!sel && idx < count - 1) {
                line(listX + 64.0f, ry + rowH, listX + listW, ry + rowH, 1.0f,
                     rgba(255, 255, 255, (int)(36 * e)));
            }
        }
        // Botao capsula "Voltar" no canto inferior direito
        SDL_FRect backCap = {SCREEN_W - 196.0f, 620.0f, 156.0f, 58.0f};
        fillRounded(backCap, 29.0f, rgba(36, 38, 48, (int)(220 * e)));
        strokeRounded(backCap, 29.0f, 1.2f, rgba(255, 255, 255, (int)(32 * e)));
        drawGlyph(GLYPH_B, backCap.x + 28.0f, backCap.y + 18.0f);
        drawText("Voltar", backCap.x + 62.0f, backCap.y + 16.0f, 21, withAlpha(WHITE, e), 0, false, false);
    } else if (app.menu.open) {
        shade(170);
        const Menu& m = app.menu;
        const int visible = 8;
        int count = std::min((int)m.items.size(), visible);
        int first = std::max(0, m.sel - visible + 1);
        float h = 100 + m.info.size() * 34.0f + count * 56.0f + 16;
        SDL_FRect p = {340, (SCREEN_H - h) / 2, 600, h};
        fillRounded(p, 22, rgba(24, 28, 46, 248));
        strokeRounded(p, 22, 1.2f, rgba(255, 255, 255, 50));
        drawText(m.title, SCREEN_W / 2, p.y + 28, 30, WHITE, 1, true);
        float y = p.y + 90;
        for (const auto& s : m.info) {
            drawText(s, p.x + 32, y, 20, rgba(210, 216, 235, 240));
            y += 34;
        }
        for (int i = first; i < first + count; i++) {
            bool sel = i == m.sel;
            SDL_FRect r = {p.x + 24, y + 4, p.w - 48, 48};
            if (sel) glowBorder(r, 24, 0.8f);
            fillRounded(r, 24, sel ? WHITE : rgba(255, 255, 255, 24));
            drawText(m.items[i].label, SCREEN_W / 2, r.y + 10, 21, sel ? DARK : WHITE, 1, false, !sel);
            y += 56;
        }
    }
    if (app.controllersOpen) {
        // Tela nativa de Controles do Switch (layout exato da referencia)
        SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(gRen, 45, 45, 45, 255);
        SDL_RenderFillRect(gRen, nullptr);
        SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);

        // Cabecalho: icone + "Controles" + linha divisoria
        iconSmallPad(66, 56, WHITE);
        drawText("Controles", 94, 38, 30, WHITE, 0, false, false);
        hLine(42, SCREEN_W - 42, 92, 1.5f, rgba(255, 255, 255, 110));

        // Ilustracao do Console + Joy-Cons no centro esquerdo
        float cx = 420.0f, cy = 340.0f;
        drawText("Console", cx, cy - 118, 22, rgba(235, 235, 235, 235), 1, false, false);
        // Joy-Con esquerdo (azul neon)
        fillRounded({cx - 114, cy - 68, 44, 128}, 18, rgba(16, 185, 230, 255));
        fillCircle(cx - 92, cy - 30, 8, rgba(25, 25, 25, 220));
        fillCircle(cx - 92, cy + 8, 6, rgba(25, 25, 25, 220));
        // Tela central branca/clara como na foto
        fillRounded({cx - 66, cy - 68, 132, 128}, 4, rgba(242, 244, 246, 255));
        // Joy-Con direito (verde neon)
        fillRounded({cx + 70, cy - 68, 44, 128}, 18, rgba(46, 204, 113, 255));
        fillCircle(cx + 92, cy - 30, 6, rgba(25, 25, 25, 220));
        fillCircle(cx + 92, cy + 8, 8, rgba(25, 25, 25, 220));
        // Indicadores de bateria reais por controle via HidPowerInfo
        u32 bat = cachedBatteryPct();
        auto drawBat = [&](float bx, float by, int pct, bool charging) {
            SDL_Color bc = charging ? rgba(87, 242, 135, 255) : WHITE;
            strokeRounded({bx - 12, by - 7, 22, 14}, 2, 1.5f, bc);
            fillRounded({bx + 10, by - 3, 3, 6}, 1, bc);
            float fw = 18.0f * clampf(pct / 100.0f, 0.12f, 1.0f);
            fillRounded({bx - 10, by - 5, fw, 10}, 1, bc);
        };
        HidPowerInfo hhL, hhR, p1S, p1L, p1R;
        std::memset(&hhL, 0, sizeof(hhL)); std::memset(&hhR, 0, sizeof(hhR));
        std::memset(&p1S, 0, sizeof(p1S)); std::memset(&p1L, 0, sizeof(p1L)); std::memset(&p1R, 0, sizeof(p1R));
        hidGetNpadPowerInfoSplit(HidNpadIdType_Handheld, &hhL, &hhR);
        hidGetNpadPowerInfoSingle(HidNpadIdType_No1, &p1S);
        hidGetNpadPowerInfoSplit(HidNpadIdType_No1, &p1L, &p1R);
        int leftPct = hhL.is_powered ? (int)(hhL.battery_level * 25) : 100;
        int rightPct = hhR.is_powered ? (int)(hhR.battery_level * 25) : 100;
        drawBat(cx - 92, cy + 86, leftPct, hhL.is_charging);
        drawBat(cx, cy + 86, (int)bat, false);
        drawBat(cx + 92, cy + 86, rightPct, hhR.is_charging);

        bool wireless = padGetStyleSet(&gInput.pad) & (HidNpadStyleTag_NpadFullKey | HidNpadStyleTag_NpadJoyDual | HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight);
        std::string batInfo = wireless
            ? format("Sem fio P1: %d%% %s | L: %d%% R: %d%%",
                     (int)(p1S.battery_level * 25), p1S.is_charging ? "(carregando)" : "",
                     (int)(p1L.battery_level * 25), (int)(p1R.battery_level * 25))
            : format("Joy-Con Esq: %d%%  |  Console: %u%%  |  Joy-Con Dir: %d%%", leftPct, bat, rightPct);
        drawText(wireless ? "Controles sem fio conectados." : "Não há outros controles conectados.",
                 cx, cy + 148, 19, rgba(210, 210, 210, 230), 1, false, false);
        drawText(batInfo, cx, cy + 178, 16, rgba(190, 225, 240, 220), 1, false, false);
        if (!app.ctrlMsg.empty()) {
            drawText(app.ctrlMsg, cx, cy + 216, 17, rgba(110, 215, 255, 240), 1, false, false);
        }

        // Botoes na coluna da direita
        const char* opts[4] = {
            "Mudar ordem ou modo de segurar",
            "Procurar controles",
            "Sincronizar novos controles",
            "Fechar"
        };
        const float bx = 760.0f, bw = 468.0f, by0 = 184.0f, bh = 72.0f, gap = 18.0f;
        for (int i = 0; i < 4; i++) {
            float ry = by0 + i * (bh + gap);
            bool sel = (i == app.ctrlSel);
            if (sel) {
                fillRounded({bx, ry, bw, bh}, 4, rgba(58, 62, 68, 255));
                strokeRounded({bx - 2, ry - 2, bw + 4, bh + 4}, 5, 3.5f, rgba(0, 200, 255, 240));
            }
            drawText(opts[i], bx + 28, ry + 22, 22, sel ? rgba(0, 220, 255, 255) : rgba(242, 242, 242, 240), 0, sel, false);
        }
        drawHints({{GLYPH_A, "Selecionar"}, {GLYPH_B, "Voltar"}});
    }
    if (app.discordOpen) {
        shade(225);
        if (!gDiscord.connected) {
            // Tela de login por QR Code real (Remote Auth v2)
            SDL_FRect card = {170, 88, 940, 540};
            fillRounded(card, 22, rgba(24, 26, 38, 252));
            strokeRounded(card, 22, 1.5f, rgba(88, 101, 242, 170));
            iconDiscord(card.x + 56, card.y + 52, rgba(88, 101, 242, 255));
            drawText("Conectar Discord", card.x + 86, card.y + 34, 30, WHITE, 0, true, false);
            drawText("Escaneie o QR Code no aplicativo do Discord no celular para entrar aqui",
                     card.x + 86, card.y + 72, 17, rgba(190, 198, 222, 225), 0, false, false);

            if (gDiscord.hasQr) {
                drawQr(gDiscord.qr, card.x + 52, card.y + 128, 300);
            } else {
                fillRounded({card.x + 52, card.y + 128, 300, 300}, 12, rgba(255, 255, 255, 18));
                float a = gTime * 4.5f;
                for (int i = 0; i < 8; i++) {
                    float ang = a + i * PI_F / 4.0f;
                    fillCircle(card.x + 202 + std::cos(ang) * 26, card.y + 278 + std::sin(ang) * 26,
                               3.5f, rgba(114, 137, 218, 80 + i * 22));
                }
                drawText(gDiscord.authRunning ? "Gerando QR..." : "Pressione A",
                         card.x + 202, card.y + 332, 17, rgba(220, 226, 245, 230), 1, false, false);
            }

            float rx = card.x + 394, rw = 498;
            fillRounded({rx, card.y + 132, rw, 140}, 14, rgba(255, 255, 255, 12));
            SDL_Color dotCol = gDiscord.authRunning ? rgba(88, 101, 242, 255) : rgba(250, 168, 26, 255);
            fillCircle(rx + 28, card.y + 168, 7, dotCol);
            drawText("Login por QR Code (Remote Auth v2)", rx + 46, card.y + 156, 20, WHITE, 0, true, false);
            {
                const int maxW = (int)rw - 48;
                const std::string& st = gDiscord.status;
                if (textWidth(st, 17) <= maxW) {
                    drawText(st, rx + 24, card.y + 196, 17, rgba(215, 222, 242, 240), 0, false, false);
                } else {
                    size_t split = st.size() / 2;
                    while (split > 0 && st[split] != ' ') split--;
                    if (split == 0) split = std::min<size_t>(44, st.size());
                    std::string l1 = st.substr(0, split);
                    std::string l2 = st.substr(split + (split < st.size() && st[split] == ' ' ? 1 : 0));
                    drawText(ellipsize(l1, 17, false, maxW), rx + 24, card.y + 192, 17, rgba(215, 222, 242, 240), 0, false, false);
                    drawText(ellipsize(l2, 17, false, maxW), rx + 24, card.y + 220, 17, rgba(215, 222, 242, 240), 0, false, false);
                }
            }

            drawText("1. Abra o Discord no seu celular", rx, card.y + 298, 18, rgba(220, 226, 242, 235), 0, false, false);
            drawText("2. Perfil > Configurações > Ler código QR", rx, card.y + 330, 18, rgba(220, 226, 242, 235), 0, false, false);
            drawText("3. Confirme o login para usar o Discord no Switch", rx, card.y + 362, 18, rgba(220, 226, 242, 235), 0, false, false);
            drawText("Opcional: Y abre as contas salvas e o login por token.", rx, card.y + 404, 16, rgba(168, 178, 205, 220), 0, false, false);
            drawHints({{GLYPH_A, "Novo QR"}, {GLYPH_Y, "Contas / token"}, {GLYPH_B, "Fechar"}});
        } else {
            // Cliente Discord completo dentro do Switch (3 colunas com destaque claro e word-wrap)
            SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(gRen, 30, 31, 34, 255);
            SDL_RenderFillRect(gRen, nullptr);
            SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);

            const SDL_Color colAccent = rgba(88, 101, 242, 255);
            // Coluna 0: Servidores / DMs
            fillRounded({0, 0, 246, SCREEN_H}, 0.5f, gDiscord.col == 0 ? rgba(36, 38, 44, 255) : rgba(28, 29, 32, 255));
            if (gDiscord.col == 0) fillRounded({0, 0, 246, 4}, 0.5f, colAccent);
            iconDiscord(32, 34, colAccent);
            drawText(ellipsize(gDiscord.username, 20, true, 180), 56, 22, 20, gDiscord.col == 0 ? WHITE : rgba(200, 206, 218, 220), 0, true, false);
            hLine(12, 234, 62, 1.0f, rgba(255, 255, 255, 26));
            int ng = (int)gDiscord.guilds.size();
            int gFirst = std::max(0, gDiscord.guildSel - 8);
            for (int i = gFirst; i < ng && i < gFirst + 12; i++) {
                float ry = 74.0f + (i - gFirst) * 46.0f;
                bool sel = (i == gDiscord.guildSel);
                if (sel) {
                    fillRounded({10, ry, 226, 40}, 8, gDiscord.col == 0 ? rgba(88, 101, 242, 238) : rgba(255, 255, 255, 28));
                }
                drawText(ellipsize(gDiscord.guilds[i].name, 17, sel, 202), 22, ry + 10, 17, sel ? WHITE : rgba(200, 205, 215, 235), 0, sel, false);
            }
            if (gDiscord.col == 0) strokeRounded({2, 2, 242, SCREEN_H - 4}, 4.0f, 2.0f, withAlpha(colAccent, 0.85f));

            // Coluna 1: Canais / DMs
            fillRounded({246, 0, 274, SCREEN_H}, 0.5f, gDiscord.col == 1 ? rgba(48, 51, 58, 255) : rgba(41, 43, 47, 255));
            if (gDiscord.col == 1) fillRounded({246, 0, 274, 4}, 0.5f, colAccent);
            drawText(gDiscord.guildSel == 0 ? "Conversas (DMs)" : "Canais de texto", 264, 22, 19,
                     gDiscord.col == 1 ? WHITE : rgba(208, 212, 222, 225), 0, true, false);
            hLine(258, 508, 62, 1.0f, rgba(255, 255, 255, 26));
            int nc = (int)gDiscord.channels.size();
            int cFirst = std::max(0, gDiscord.chanSel - 9);
            for (int i = cFirst; i < nc && i < cFirst + 12; i++) {
                float ry = 74.0f + (i - cFirst) * 46.0f;
                bool sel = (i == gDiscord.chanSel);
                if (sel) {
                    fillRounded({256, ry, 254, 40}, 8, gDiscord.col == 1 ? rgba(88, 101, 242, 238) : rgba(255, 255, 255, 28));
                }
                drawText(ellipsize(gDiscord.channels[i].name, 17, sel, 232), 268, ry + 10, 17, sel ? WHITE : rgba(196, 200, 210, 235), 0, sel, false);
            }
            if (gDiscord.col == 1) strokeRounded({248, 2, 270, SCREEN_H - 4}, 4.0f, 2.0f, withAlpha(colAccent, 0.85f));

            // Coluna 2: Mensagens com quebra de linha (word-wrap) + composer
            fillRounded({520, 0, 760, SCREEN_H}, 0.5f, gDiscord.col == 2 ? rgba(54, 57, 64, 255) : rgba(47, 49, 54, 255));
            if (gDiscord.col == 2) fillRounded({520, 0, 760, 4}, 0.5f, colAccent);
            drawText(ellipsize(gDiscord.activeChanName, 21, true, 390), 542, 20, 21, WHITE, 0, true, false);
            drawText("L/R ou ←/→: colunas  |  ZL: fechar", 1140, 25, 14, rgba(182, 188, 202, 225), 2, false, false);
            hLine(520, SCREEN_W, 62, 1.0f, rgba(255, 255, 255, 24));

            float my = 586.0f;
            int nm = (int)gDiscord.messages.size();
            int endIdx = std::max(0, nm - gDiscord.chatScroll);
            for (int i = endIdx - 1; i >= 0 && my > 76.0f; i--) {
                const DiscMsg& dm = gDiscord.messages[i];
                // marca a mensagem que o botao X responde
                if (gDiscord.col == 2 && i == endIdx - 1) drawText("◄ X: responder", 1252, 48, 14, rgba(160, 180, 255, 230), 2, false, false);
                std::vector<std::string> lines = wrapTextLines(dm.content, 17, false, 704);
                for (int li = (int)lines.size() - 1; li >= 0 && my > 72.0f; li--) {
                    my -= 22.0f;
                    drawText(lines[li], 544, my, 17, rgba(232, 236, 242, 248), 0, false, false);
                }
                if (my > 72.0f) {
                    my -= 22.0f;
                    drawText(dm.author + (dm.time.empty() ? "" : "  " + dm.time), 544, my, 15, rgba(145, 165, 255, 245), 0, true, false);
                }
                my -= 10.0f;
            }
            if (nm == 0) {
                drawText(gDiscord.clientBusy ? "Carregando mensagens..." : "Sem mensagens neste canal.", 900, 320, 19, rgba(180, 185, 198, 220), 1, false, false);
            } else if (gDiscord.chatScroll > 0) {
                drawText(format("↑ Rolando histórico (%d acima) — ↓ para recentes", gDiscord.chatScroll), 900, 74, 14, rgba(160, 180, 255, 225), 1, false, false);
            }
            if (gDiscord.col == 2) strokeRounded({522, 2, 756, SCREEN_H - 4}, 4.0f, 2.0f, withAlpha(colAccent, 0.85f));

            // Caixa de envio
            SDL_FRect inp = {540, 606, 720, 48};
            fillRounded(inp, 10, rgba(60, 63, 70, 255));
            if (gDiscord.col == 2) strokeRounded(inp, 10, 2.0f, colAccent);
            drawText(gDiscord.col == 2 ? "Pressione A para escrever uma mensagem..." : "Mova para o chat (→ / R) para responder", 560, 619, 17, rgba(182, 188, 202, 235), 0, false, false);

            drawHints({{GLYPH_A, gDiscord.col == 2 ? "Enviar" : "Abrir"}, {GLYPH_X, "Responder"}, {GLYPH_Y, "Contas"}, {GLYPH_B, "Voltar"}});
        }
    }
    if (app.toastTime > 0) {
        float a = clampf(app.toastTime * 2, 0, 1);
        float w = textWidth(app.toast, 20) + 48.0f;
        SDL_FRect r = {SCREEN_W - w - 40, 80, w, 46};
        fillRounded(r, 23, rgba(30, 34, 54, (int)(240 * a)));
        drawText(app.toast, r.x + 24, r.y + 10, 20, withAlpha(WHITE, a));
    }
    if (app.launchTime > 0 && current()) {
        const Item& g = *current();
        const float in = clampf(app.launchTime / 0.45f, 0, 1);
        const float k = clampf(app.launchTime / LAUNCH_SECONDS, 0, 1);
        if (gTheme == 1) {
            drawAtmosphere();
            float w = 236 + 120 * in;
            drawCard(g, {(SCREEN_W - w) / 2, (SCREEN_H - w) / 2, w, w}, 3, 1.0f);
        } else {
            SDL_Texture* t = gWalls.get(g.id) ? gWalls.get(g.id) : g.blur;
            shade((int)(in * 255));
            if (t) {
                float z = 1.0f + 0.08f * k;
                SDL_FRect r = {SCREEN_W * (1 - z) / 2, SCREEN_H * (1 - z) / 2, SCREEN_W * z, SCREEN_H * z};
                fillRounded(r, 0.5f, rgba(255, 255, 255, (int)(255 * in)), t, coverUV(t, SCREEN_W, SCREEN_H));
            }
        }
    }
    // Volta do jogo: a arte encolhe e revela o launcher.
    if (app.returnTime > 0) {
        const float a = clampf(app.returnTime / 0.8f, 0, 1);
        SDL_Texture* t = gTheme == 1 ? nullptr : gWalls.get(gReturnArtId);
        if (t) {
            float z = 1.0f + 0.14f * a * a;
            SDL_FRect r = {SCREEN_W * (1 - z) / 2, SCREEN_H * (1 - z) / 2, SCREEN_W * z, SCREEN_H * z};
            fillRounded(r, 0.5f, rgba(255, 255, 255, (int)(255 * a)), t, coverUV(t, SCREEN_W, SCREEN_H));
        } else {
            shade((int)(255 * a));
        }
    }
    if (app.fade > 0) shade((int)(app.fade * app.fade * 255));
}

static void renderLock() {
    float pulse = 0.5f + 0.5f * std::sin(gTime * 2.2f);
    const Profile* prof = (!gProfiles.empty() && app.activeProfile >= 0 && app.activeProfile < (int)gProfiles.size())
        ? &gProfiles[app.activeProfile] : nullptr;

    if (gTheme == 1) {
        // Tema 1 (PS4): fundo Flow conforme gColor, barra superior translúcida,
        // relógio grande, avatar + nome centralizados e aviso pulsante na base.
        drawAtmosphere();
        drawParticles(0.45f);
        SDL_SetRenderDrawColor(gRen, 0, 0, 0, 74);
        SDL_FRect topBar = {0, 0, (float)SCREEN_W, 56.0f};
        SDL_RenderFillRectF(gRen, &topBar);
        hLine(0, SCREEN_W, 56.0f, 1.0f, rgba(255, 255, 255, 38));
        drawText("Nintendo Switch", 36, 17, 19, rgba(232, 238, 250, 225), 0, false, false);
        if (gPsmOk) drawText(format("%u%%", cachedBatteryPct()), SCREEN_W - 140, 17, 18, rgba(235, 240, 250, 230), 2, false, false);
        drawText(clockText(), SCREEN_W - 36, 17, 19, WHITE, 2, false, false);

        drawText(clockText(), 96, 210, 76, WHITE, 0, true);
        drawText("Modo de Repouso encerrado", 100, 304, 21, rgba(220, 230, 248, 200), 0, false, false);

        float acx = SCREEN_W * 0.5f + 130.0f;
        float acy = 335.0f;
        if (prof) {
            glow(acx, acy, 200, 200, rgba(255, 255, 255, (int)(32 + 24 * pulse)));
            strokeCircle(acx, acy, 64.0f, 2.5f, rgba(255, 255, 255, 190));
            drawAvatar(*prof, acx, acy, 58.0f, 1.0f);
            drawText(ellipsize(prof->name, 26, true, 360), acx, acy + 78.0f, 26, WHITE, 1, true);
        }

        int pa = (int)(165 + 90 * pulse);
        iconSmallPad(SCREEN_W / 2.0f - 235.0f, 613.0f, rgba(255, 255, 255, pa));
        drawText("Pressione qualquer botão para continuar", SCREEN_W / 2.0f + 12.0f, 600.0f, 22, rgba(255, 255, 255, pa), 1, false, true);
    } else {
        // PS5 e Switch: feixe, ondas, particulas e um par de Joy-Con no centro.
        drawAtmosphere();
        drawParticles(1.0f);
        drawText(clockText(), SCREEN_W - 48, 34, 26, WHITE, 2);
        drawText("Pressione qualquer botão no seu controle.", SCREEN_W / 2, 150, 24, WHITE, 1);
        const float cx = SCREEN_W / 2.0f, cy = 396.0f;
        glow(cx, cy, 340, 340, rgba(200, 215, 255, (int)(45 + 45 * pulse)));
        strokeCircle(cx, cy, 100 + 3 * pulse, 2.5f, rgba(255, 255, 255, 220));
        const SDL_Color ink = rgba(22, 28, 52, 255);
        // Joy-Con esquerdo: analogico em cima, direcionais embaixo, botao -
        fillRounded({cx - 50, cy - 62, 44, 124}, 20, WHITE);
        fillCircle(cx - 28, cy - 28, 11, ink);
        for (int i = 0; i < 4; i++) {
            const float dx[4] = {0, 0, -10, 10}, dy[4] = {-10, 10, 0, 0};
            fillCircle(cx - 28 + dx[i], cy + 18 + dy[i], 4.5f, ink);
        }
        line(cx - 22, cy - 50, cx - 12, cy - 50, 3, ink);
        // Joy-Con direito: botoes em cima, analogico embaixo, botao +
        fillRounded({cx + 6, cy - 62, 44, 124}, 20, WHITE);
        for (int i = 0; i < 4; i++) {
            const float dx[4] = {0, 0, -10, 10}, dy[4] = {-10, 10, 0, 0};
            fillCircle(cx + 28 + dx[i], cy - 28 + dy[i], 4.5f, ink);
        }
        fillCircle(cx + 28, cy + 18, 11, ink);
        line(cx + 13, cy - 50, cx + 23, cy - 50, 3, ink);
        line(cx + 18, cy - 55, cx + 18, cy - 45, 3, ink);
    }
    if (app.fade > 0) shade((int)(app.fade * app.fade * 255));
}

static void onApplet(AppletHookType hook, void*) {
    if (hook == AppletHookType_RequestToDisplay) {
        appletApproveToDisplay();
        if (gIsQlaunch && !gGameInFront) gQlaunchNeedForeground = true;

    } else if (hook == AppletHookType_OnResume) {
        if (gIsQlaunch && !gHasRunningApp) {
            gQlaunchNeedForeground = true;
        }
        // No HOME, so bloqueia depois de um repouso de verdade (nao ao abrir jogos).
        if (app.screen == SCR_HOME && (!gIsQlaunch || gSleepRequested)) {
            gSleepRequested = false;
            app.locked = true;
            app.fade = 1.0f;
        }
        gPlayTimeGen++;
        gBatteryNext = 0;
    }
}

static void requestSleep() {
    if (!gGameInFront) gSleepRequested = true;
    appletStartSleepSequence(true);
}

// libnx does not dispatch system HOME key messages to ordinary hooks.
static bool pumpEvents() {
    if (!gIsQlaunch) return appletMainLoop();
    constexpr u32 homePress = 20, powerPress = 22, appExited = 6;
    u32 msg = 0;
    for (int n = 0; n < 12 && R_SUCCEEDED(appletGetMessage(&msg)); ++n) {
        if (msg == 1) gGameInFront = false;  // ChangeIntoForeground
        if (msg == homePress ||
            (msg == appExited && (!gHasRunningApp || appletApplicationCheckFinished(&gRunningApp))))
            gQlaunchNeedForeground = true;
        if (msg == powerPress || msg == 27 || msg == 28 || msg == 29)
            requestSleep();
        if (msg == 26 && gSleepRequested && app.screen == SCR_HOME) {  // FinishedSleepSequence
            gSleepRequested = false;
            app.locked = true;
            app.fade = 1.0f;
        }
        if (!appletProcessMessage(msg)) return false;
    }
    AppletStorage storage{};
    if (R_SUCCEEDED(appletPopFromGeneralChannel(&storage))) {
        u32 header[4]{};
        if (R_SUCCEEDED(appletStorageRead(&storage, 0, header, sizeof header)) &&
            header[0] == 0x534D4153) {
            if (header[2] == 2) gQlaunchNeedForeground = true;
            if (header[2] == 3) requestSleep();
        }
        appletStorageClose(&storage);
    }
    return true;
}

// Estimate allocator headroom, not a guarantee of a contiguous allocation.
extern "C" { extern char *fake_heap_start, *fake_heap_end; }
static size_t heapAvailable(const char* stage = nullptr) {
    const size_t capacity = (uintptr_t)fake_heap_end - (uintptr_t)fake_heap_start;
    const auto info = mallinfo();
    const size_t used = (size_t)info.uordblks;
    const size_t avail = capacity > used ? capacity - used : 0;
    if (stage) {
        char msg[160];
        snprintf(msg, sizeof(msg), "%s: heap=%zu KiB free~%zu KiB items=%zu", stage,
                 capacity / 1024, avail / 1024, gItems.size());
        bootLog(msg);
    }
    return avail;
}

static const char* loadStep = "Perfis";
static void loadingScreen(int count) {
    if (count % 4 != 0) return;
    gFrame++;
    SDL_SetRenderDrawColor(gRen, 12, 24, 49, 255);
    SDL_RenderClear(gRen);
    drawText("PS5Launcher   /   1.0.6", 640, 282, 30, WHITE, 1, true, false);
    drawText(format("%s   %d", loadStep, count), 640, 358, 21, rgba(158, 211, 255, 255), 1);
    SDL_RenderPresent(gRen);
    if (!pumpEvents()) app.running = false;
}

// ============================================================================
//  main
// ============================================================================
int main(int argc, char** argv) {
    gAppletType = appletGetAppletType();
    gIsQlaunch = gBootAsQlaunch || (gAppletType == AppletType_SystemApplet);
    // The NSO has no bundled NRO RomFS. Never mount stock HOME assets as ours.
    bool romfsOk = !gIsQlaunch && R_SUCCEEDED(romfsInit());
    bootLog("Entered main");
    if (gIsQlaunch) heapAvailable("Main");
    bool sockets = false, curlOk = false;
    mkdir(MEDIA_DIR, 0777);
    mkdir(CACHE_DIR, 0777);
    mkdir(BASE_DIR "/sfx", 0777);
    mkdir(BASE_DIR "/sfx/ps4", 0777);
    mkdir(BASE_DIR "/sfx/ps5", 0777);
    mkdir(BASE_DIR "/sfx/modern", 0777);
    mkdir(BASE_DIR "/my-pictures", 0777);

    bootLog("SDL video");
    bool ok = SDL_Init(SDL_INIT_VIDEO) == 0;
    bool plOk = false;
    if (ok) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
        bootLog("SDL window");
        gWindow = SDL_CreateWindow("PS5Launcher", 0, 0, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN);
        bootLog("SDL renderer");
        if (gWindow) gRen = SDL_CreateRenderer(gWindow, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (gWindow && !gRen) gRen = SDL_CreateRenderer(gWindow, -1, SDL_RENDERER_SOFTWARE);
        ok = gRen != nullptr;
    }
    if (ok) {
        // Probe graphics independently of shared fonts, network, profiles and storage scans.
        SDL_SetRenderDrawColor(gRen, 14, 44, 41, 255);
        SDL_RenderClear(gRen);
        SDL_Rect stripe{480, 355, 320, 10};
        SDL_SetRenderDrawColor(gRen, 98, 255, 142, 255);
        SDL_RenderFillRect(gRen, &stripe);
        bootLog("First present begin");
        SDL_RenderPresent(gRen);
        bootLog("First present returned");
        if (gIsQlaunch) SDL_Delay(450);
        plOk = R_SUCCEEDED(traceResult("plInitialize", plInitialize(PlServiceType_User)));
        const bool ttfOk = TTF_Init() == 0;
        ok = ttfOk && plOk && R_SUCCEEDED(traceResult("font", plGetSharedFontByType(&gFontData, PlSharedFontType_Standard)));
    }

    if (ok) {
        static AppletHookCookie cookie;
        appletHook(&cookie, onApplet, nullptr);
        SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
        loadStep = "Serviços";
        loadingScreen(0);
        gNsOk = R_SUCCEEDED(traceResult("nsInitialize", nsInitialize()));
        bootLog("nifmInitialize");
        gNifmOk = R_SUCCEEDED(nifmInitialize(NifmServiceType_Admin)) ||
                  R_SUCCEEDED(nifmInitialize(NifmServiceType_System)) ||
                  R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
        gSetSysOk = R_SUCCEEDED(traceResult("setsysInitialize", setsysInitialize()));
        gLblOk = R_SUCCEEDED(traceResult("lblInitialize", lblInitialize()));
        gPsmOk = R_SUCCEEDED(traceResult("psmInitialize", psmInitialize()));
        gAccOk = R_SUCCEEDED(traceResult("accountInitialize", accountInitialize(AccountServiceType_System)));
        gPdmOk = R_SUCCEEDED(traceResult("pdmqryInitialize", pdmqryInitialize()));
        bootLog("Initializing network");
        sockets = R_SUCCEEDED(traceResult("socketInitializeDefault", socketInitializeDefault()));
        curlOk = sockets && curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
        bootLog("SDL image");
        int imgFlags = IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG | IMG_INIT_WEBP);
        gWebpOk = (imgFlags & IMG_INIT_WEBP) != 0;
        srand((unsigned)time(nullptr));
        PlFontData ext;
        if (plOk && R_SUCCEEDED(plGetSharedFontByType(&ext, PlSharedFontType_NintendoExt)))
            gExtFont = TTF_OpenFontRW(SDL_RWFromConstMem(ext.address, (int)ext.size), 1, 22);
        bootLog("Graphics resources");
        createGlow();
        createVignette();
        initParticles();
        loadStep = "Perfis";
        bootLog("Loading profiles");
        loadingScreen(0);
        loadProfiles();
        clampActiveProfile();
        loadStep = "Jogos";
        bootLog("Loading games");
        if (gIsQlaunch) heapAvailable("Before scan");
        loadGames(loadingScreen);
        loadStep = "Homebrews";
        bootLog("Loading homebrews");
        loadHomebrews(argc > 0 ? argv[0] : "", loadingScreen);
        addSystem(K_ALBUM, "sys:album", "Álbum", 0xFF00000000000001ULL);
        addSystem(K_MUSIC, "sys:music", "Música", 0xFF00000000000002ULL);
        bootLog("Loading layout");
        loadLayout();
        const char* folders[3] = {"Jogos", "Mídia", "Homebrews"};
        for (int t = 0; t < 3; t++) {
            addSystem(K_FOLDER, folders[t], folders[t], 0xFF00000000000010ULL + t);
            gItems.back().tab = 9;
            gItems.back().order = t;
        }
        addSystem(K_LIBRARY, "Biblioteca", "Biblioteca de Jogos", 0xFF00000000000020ULL);
        gItems.back().tab = 9;
        buildView(0);
        loadRecent();
        loadConfig();
        if (gIsQlaunch) {
            heapAvailable("Metadata ready");
            bootLog("HOME audio deferred until manual activation");
        } else {
            enableLauncherAudio();
        }
        // Do not load stored Discord credentials in the test build.

        app.locked = false;
        bootLog("Input");
        gInput.init();
        bootLog("Input ready");
        if (gIsQlaunch) qlaunchGainForeground();
        Uint64 last = SDL_GetPerformanceCounter();
        const double freq = (double)SDL_GetPerformanceFrequency();
        bool firstFrame = true;
        unsigned menuFrames = 0;
        bool logosStarted = false, wallsStarted = false;
        bootLog("Ready");
        bool wasInGame = false;
        while (app.running && pumpEvents()) {
            if (gIsQlaunch && gQlaunchNeedForeground) {
                gQlaunchNeedForeground = false;
                gGameInFront = false;
                qlaunchGainForeground();
            }
            if (gIsQlaunch && gHasRunningApp && gGameInFront &&
                !appletApplicationCheckFinished(&gRunningApp)) {
                wasInGame = true;
                SDL_Delay(16);
                continue;
            }
            if (wasInGame) {
                wasInGame = false;
                app.returnTime = 0.8f;
            }
            Uint64 now = SDL_GetPerformanceCounter();
            float dt = clampf((float)((now - last) / freq), 0.0f, 0.1f);
            last = now;
            gFrame++;

            SDL_Event e;
            while (SDL_PollEvent(&e))
                if (e.type == SDL_QUIT && !gIsQlaunch) app.running = false;

            gInput.update(dt);
            handleInput(gInput.down);
            if (!app.running) break;
            const bool menu = gIsQlaunch && !app.locked && app.screen == SCR_HOME;
            if (menu && !menuFrames) heapAvailable("Before menu");
            if (menu && menuFrames && wallsStarted && gAllowHomeArtwork) {
                covers::update(gItems, gView, app.game, app.grid, app.bgCur, app.bgPrev,
                    gFrame, true, dropIcon, [](Item& item) { loadIcon(item); });
            }
            update(dt);
            // O jogo acabou de receber a tela: mantem a arte como ultimo quadro
            // em vez de redesenhar o menu por cima.
            if (gIsQlaunch && gHasRunningApp && gGameInFront) {
                wasInGame = true;
                continue;
            }

            SDL_SetRenderDrawColor(gRen, 0, 0, 0, 255);
            SDL_RenderClear(gRen);
            if (app.locked) renderLock();
            else {
                if (app.screen == SCR_PROFILES) renderProfiles();
                else renderHome();
                renderOverlays();
            }
            SDL_RenderPresent(gRen);
            if (menu && menuFrames < 120) {
                ++menuFrames;
                if (menuFrames == 1) heapAvailable("First menu present returned");
                if (menuFrames == 30) heapAvailable("Covers window");
                if (menuFrames == 120) heapAvailable("Menu frame 120");
            }
            if (gIsQlaunch && gAllowHomeArtwork && (firstFrame || (gFrame % 15 == 0)) &&
                heapAvailable() < 32u * 1024 * 1024) {
                heapAvailable("Low memory, pausing artwork");
                gAllowHomeArtwork = false;
            }
            if (firstFrame) {
                bootLog("First UI present returned");
                firstFrame = false;
            } else if (!logosStarted) {
                logosStarted = true;
                bootLog("Starting logos");
                if (gAllowHomeArtwork) gLogos.init();
                bootLog(gLogos.thread ? "Logos ready" : "Logos unavailable");
            } else if (!wallsStarted) {
                wallsStarted = true;
                bootLog("Starting wallpapers");
                if (gAllowHomeArtwork) gWalls.init(curlOk);
                bootLog(gWalls.thread ? "Wallpapers ready" : "Wallpapers unavailable");
            }
        }
        bootLog("Leaving main loop");
        appletUnhook(&cookie);
    } else {
        bootLog("Startup failed");
        bootLog(SDL_GetError());
    }

    // ---- limpeza ----
    discardPreparedApp();
    clearRunningApp();
    if (gJob.busy()) {
        SDL_AtomicSet(&gJob.cancel, 1);
        SDL_WaitThread(gJob.thread, nullptr);
    }
    for (auto& r : gJob.results)
        if (r.surf) SDL_FreeSurface(r.surf);
    freeArt();
    showAlbum(-1);
    gLogos.shutdown();
    gWalls.shutdown();
    gDiscord.shutdown();
    gAudio.shutdown();
    for (auto& g : gItems) {
        if (g.icon) SDL_DestroyTexture(g.icon);
        if (g.blur) SDL_DestroyTexture(g.blur);
    }
    for (auto& p : gProfiles)
        if (p.avatar) SDL_DestroyTexture(p.avatar);
    for (auto& t : gTextCache) SDL_DestroyTexture(t.second.tex);
    for (auto& t : gGlyphs)
        if (t.second) SDL_DestroyTexture(t.second);
    for (auto& f : gFonts)
        if (f.second) TTF_CloseFont(f.second);
    if (gExtFont) TTF_CloseFont(gExtFont);
    if (gVignette) SDL_DestroyTexture(gVignette);
    if (gGlow) SDL_DestroyTexture(gGlow);
    if (gRen) SDL_DestroyRenderer(gRen);
    if (gWindow) SDL_DestroyWindow(gWindow);
    if (mixerInitialized) Mix_Quit();
    TTF_Quit();
    IMG_Quit();
    SDL_Quit();

    if (curlOk) curl_global_cleanup();
    if (sockets) socketExit();
    if (gPdmOk) pdmqryExit();
    if (gAccOk) accountExit();
    if (gNsOk) nsExit();
    if (gLblOk) lblExit();
    if (gSetSysOk) setsysExit();
    if (gNifmOk) nifmExit();
    if (gPsmOk) psmExit();
    if (plOk) plExit();
    if (romfsOk) romfsExit();

    startup::stop();
    if (gPowerExit != PWR_NONE) performPowerExit(gPowerExit);
    return ok ? 0 : 1;
}
