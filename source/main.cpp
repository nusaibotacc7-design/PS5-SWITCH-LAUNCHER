// PS5Launcher - source/main.cpp
// Launcher homebrew para Nintendo Switch (1280x720 @ 60 FPS)
// libnx + SDL2 + SDL2_image + SDL2_ttf + SDL2_mixer + libcurl

#include <switch.h>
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
#include <utility>
#include <vector>
#include <sys/stat.h>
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
static int           gTheme = 0;  // 0 = PS5, 1 = PS4
static int           gColor = 0;  // fundo PS4: azul, vermelho, roxo
static bool          gWebpOk = false;
static bool          gPsmOk = false;
static bool          gNifmOk = false;
static bool          gPdmOk = false;
static bool          gNsOk = false;
static bool          gAccOk = false;
static u32           gPlayTimeGen = 0;
static u32           gBatteryNext = 0;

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
    const int seg = rad > 30 ? 12 : (rad > 8 ? 6 : 3);
    const float cx[4] = {r.x + r.w - rad, r.x + rad, r.x + rad, r.x + r.w - rad};
    const float cy[4] = {r.y + r.h - rad, r.y + r.h - rad, r.y + rad, r.y + rad};
    pts.clear();
    nrm.clear();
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
    roundedPath(r, rad, pts, nrm);
    int n = (int)pts.size();
    v.clear();
    idx.clear();
    auto vert = [&](float x, float y, Uint8 a) {
        SDL_Vertex s;
        s.position = {x, y};
        s.color = col;
        s.color.a = a;
        s.tex_coord = {uv.x + uv.w * clampf((x - r.x) / r.w, 0, 1), uv.y + uv.h * clampf((y - r.y) / r.h, 0, 1)};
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

static void line(float x1, float y1, float x2, float y2, float th, SDL_Color c) {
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
    fillCircle(x1, y1, th * 0.5f, c);
    fillCircle(x2, y2, th * 0.5f, c);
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
static std::map<std::string, TextTex> gTextCache;
static u32 gFrame = 0;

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
    std::string key = format("%d%c|", size, bold ? 'b' : 'n') + s;
    auto it = gTextCache.find(key);
    if (it != gTextCache.end()) {
        it->second.used = gFrame;
        return &it->second;
    }
    TTF_Font* f = font(size, bold);
    if (!f || s.empty()) return nullptr;
    SDL_Surface* sf = TTF_RenderUTF8_Blended(f, s.c_str(), WHITE);
    if (!sf) return nullptr;
    TextTex t = {SDL_CreateTextureFromSurface(gRen, sf), sf->w, sf->h, gFrame};
    SDL_FreeSurface(sf);
    if (!t.tex) return nullptr;
    if (gTextCache.size() > 300) {
        for (auto i = gTextCache.begin(); i != gTextCache.end();) {
            if (gFrame - i->second.used > 120) {
                SDL_DestroyTexture(i->second.tex);
                i = gTextCache.erase(i);
            } else ++i;
        }
    }
    return &(gTextCache[key] = t);
}

static int textWidth(const std::string& s, int size, bool bold = false) {
    static std::map<std::string, int> cache;
    std::string k = format("%d%c|", size, bold ? 'b' : 'n') + s;
    auto it = cache.find(k);
    if (it != cache.end()) return it->second;
    int w = 0, h = 0;
    TTF_Font* f = font(size, bold);
    if (f) TTF_SizeUTF8(f, s.c_str(), &w, &h);
    if (cache.size() > 2000) cache.clear();
    cache[k] = w;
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

    // Pad ambiente quente estilo PS5 em loop perfeito (ciclos inteiros)
    void synthAmbient() {
        const float len = 16.0f;
        int frames = (int)(len * rate);
        ambientPcm.resize(frames * channels);
        // Acorde etereo quente Fmaj9 (graves aveludados + quintas suaves)
        const float base[5] = {87.31f, 130.81f, 164.81f, 196.00f, 246.94f};
        float f[5];
        for (int k = 0; k < 5; k++) f[k] = std::round(base[k] * len) / len;
        float lp[2] = {0.0f, 0.0f};
        const float lpAlpha = clampf(2.0f * PI_F * 680.0f / rate, 0.01f, 0.5f);
        for (int i = 0; i < frames; i++) {
            float t = (float)i / rate;
            for (int c = 0; c < channels; c++) {
                float s = 0.0f;
                for (int k = 0; k < 5; k++) {
                    float lfo = 0.58f + 0.42f * std::sin(2 * PI_F * t * (k + 1) / len + k * 1.4f + c * 1.05f);
                    float w = 2 * PI_F * f[k] * t + (c == 1 ? 0.08f * k : 0.0f);
                    s += (std::sin(w) + 0.14f * std::sin(w * 2.0f)) * lfo * (0.048f - k * 0.006f);
                }
                int ch = c < 2 ? c : 0;
                lp[ch] += (s - lp[ch]) * lpAlpha;
                ambientPcm[i * channels + c] = (Sint16)(clampf(lp[ch], -1, 1) * 32000);
            }
        }
    }

    static std::string findSfx(const char* name) {
        std::string a = std::string("romfs:/sfx/") + name;
        if (fileExists(a)) return a;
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
        for (int i = 0; i < SFX_COUNT; i++) {
            std::string p = findSfx((std::string(gTheme ? "ps4/" : "ps5/") + names[i]).c_str());
            if (p.empty() && !gTheme) p = findSfx(names[i]);
            if (!p.empty()) chunk[i] = Mix_LoadWAV(p.c_str());
        }
        if (s16 && gTheme) {
            if (!chunk[SFX_MOVE]) synth(pcm[SFX_MOVE], 0.08f, {{988, 0, 0.07f, 0.18f, 55}});
            if (!chunk[SFX_SELECT]) synth(pcm[SFX_SELECT], 0.35f, {{660, 0, 0.14f, 0.2f, 18}, {990, 0.08f, 0.24f, 0.18f, 14}});
            if (!chunk[SFX_BACK]) synth(pcm[SFX_BACK], 0.22f, {{494, 0, 0.1f, 0.2f, 24}, {330, 0.06f, 0.14f, 0.2f, 20}});
            if (!chunk[SFX_TAB]) synth(pcm[SFX_TAB], 0.2f, {{740, 0, 0.1f, 0.16f, 28}, {1110, 0.04f, 0.12f, 0.12f, 28}});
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

    void init() {
        if (Mix_OpenAudio(48000, AUDIO_S16SYS, 2, 1024) != 0) return;
        ok = true;
        Uint16 fmt = 0;
        Mix_QuerySpec(&rate, &fmt, &channels);
        Mix_AllocateChannels(8);
        Mix_ReserveChannels(1);
        s16 = fmt == AUDIO_S16SYS;
        loadSfx();
        std::string bgm = findSfx("bgm.ogg");
        if (!bgm.empty()) music = Mix_LoadMUS(bgm.c_str());
        if (!music && s16) {
            synthAmbient();
            ambient = Mix_QuickLoad_RAW((Uint8*)ambientPcm.data(), (Uint32)(ambientPcm.size() * sizeof(Sint16)));
        }
        setMusic(musicOn);
    }

    void setMusic(bool on) {
        musicOn = on;
        if (!ok) return;
        if (!on) {
            Mix_HaltMusic();
            Mix_HaltChannel(0);
        } else if (music) {
            Mix_VolumeMusic(MIX_MAX_VOLUME / 3);
            Mix_FadeInMusic(music, -1, 1500);
        } else if (ambient) {
            Mix_Volume(0, MIX_MAX_VOLUME / 2);
            Mix_FadeInChannel(0, ambient, -1, 1500);
        }
    }

    void play(Sfx s) {
        if (ok && sfxOn && chunk[s]) Mix_PlayChannel(-1, chunk[s], 0);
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
    if (!out) return conv;
    SDL_SetSurfaceBlendMode(conv, SDL_BLENDMODE_NONE);
    SDL_SoftStretchLinear(conv, nullptr, out, nullptr);
    SDL_FreeSurface(conv);
    return out;
}

// Le icone e dados de um .nro
static SDL_Surface* readNro(const std::string& path, std::string* name, std::string* author, std::string* version) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    SDL_Surface* icon = nullptr;
    NroHeader h;
    NroAssetHeader a;
    if (fseek(f, sizeof(NroStart), SEEK_SET) == 0 && fread(&h, sizeof(h), 1, f) == 1 && h.magic == NROHEADER_MAGIC &&
        fseek(f, h.size, SEEK_SET) == 0 && fread(&a, sizeof(a), 1, f) == 1 && a.magic == NROASSETHEADER_MAGIC) {
        if (a.icon.size > 0 && a.icon.size < 2 * 1024 * 1024) {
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
static void loadIcon(Item& it, SDL_Surface* original = nullptr) {
    if (it.icon) SDL_DestroyTexture(it.icon);
    if (it.blur) SDL_DestroyTexture(it.blur);
    it.icon = it.blur = nullptr;
    it.iconW = it.iconH = 0;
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
                if (iconSize > 0) icon = loadSurfaceFromMem(ctl->icon, iconSize);
            }
            if (g.name.empty()) g.name = g.key;
            if (g.publisher.empty()) g.publisher = "Nintendo Switch";
            g.original = g.name;
            loadIcon(g, icon);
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
    SDL_Surface* icon = readNro(path, &b.name, &b.publisher, &b.version);
    if (b.name.empty()) b.name = file.substr(0, file.size() - 4);
    if (b.publisher.empty()) b.publisher = "Homebrew";
    b.original = b.name;
    loadIcon(b, icon);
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
    loadIcon(it);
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
    fprintf(f, "%d %d %d %d\n", gAudio.sfxOn ? 1 : 0, gAudio.musicOn ? 1 : 0, gTheme, gColor);
    fclose(f);
}
static void loadConfig() {
    FILE* f = fopen(BASE_DIR "/config.txt", "r");
    if (!f) return;
    int a = 1, b = 1, t = 0, c = 0;
    if (fscanf(f, "%d %d %d %d", &a, &b, &t, &c) >= 2) { gColor = c >= 0 && c < 3 ? c : 0; gAudio.sfxOn = a; gAudio.musicOn = b; gTheme = t == 1; }
    fclose(f);
}

static void buildFull(int tab) {
    gView.clear();
    if (tab < 0) {
        for (auto& k : gRecent)
            for (size_t i = 0; i < gItems.size(); i++)
                if (gItems[i].key == k && gItems[i].kind == K_GAME && !gItems[i].hidden) gView.push_back((int)i);
        if (gTheme) {
            if (gView.empty())
                for (size_t i = 0; i < gItems.size(); i++)
                    if (gItems[i].tab == 0 && !gItems[i].hidden) gView.push_back((int)i);
            for (size_t i = 0; i < gItems.size(); i++)
                if (gItems[i].kind == K_FOLDER) gView.push_back((int)i);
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
struct Wallpapers {
    SDL_Thread* thread = nullptr;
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
        SDL_Surface* conv = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGBA32, 0);
        SDL_FreeSurface(s);
        if (!conv || (conv->w <= 960 && conv->h <= 540)) return conv;
        float k = std::max(960.0f / conv->w, 540.0f / conv->h);
        if (k >= 1.0f) return conv;
        SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, (int)(conv->w * k), (int)(conv->h * k), 32, SDL_PIXELFORMAT_RGBA32);
        if (!out) return conv;
        SDL_SetSurfaceBlendMode(conv, SDL_BLENDMODE_NONE);
        SDL_SoftStretchLinear(conv, nullptr, out, nullptr);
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
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1U << 1);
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
        thread = SDL_CreateThreadWithStackSize(run, "wallpapers", 512 * 1024, this);
    }

    void request(u64 id, bool force = false) {
        if (!thread) return;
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

    // Converte resultados em texturas; nunca remove as que estao na tela
    void poll(SDL_Texture*& cur, SDL_Texture*& prev) {
        if (!mtx) return;
        std::vector<std::pair<u64, SDL_Surface*>> got;
        SDL_LockMutex(mtx);
        got.swap(done);
        SDL_UnlockMutex(mtx);
        for (auto& r : got) {
            if (pending == r.first) pending = 0;
            if (!r.second) {
                failedAt[r.first] = SDL_GetTicks();
                continue;
            }
            SDL_Texture* t = textureFromSurface(r.second);
            SDL_FreeSurface(r.second);
            if (!t) continue;
            auto old = textures.find(r.first);
            if (old != textures.end()) {
                if (cur == old->second) cur = nullptr;
                if (prev == old->second) prev = nullptr;
                SDL_DestroyTexture(old->second);
                order.erase(std::remove(order.begin(), order.end(), r.first), order.end());
            }
            textures[r.first] = t;
            order.push_back(r.first);
            for (size_t i = 0; order.size() > 8 && i < order.size();) {
                SDL_Texture* v = textures[order[i]];
                if (v == cur || v == prev) {
                    i++;
                    continue;
                }
                SDL_DestroyTexture(v);
                textures.erase(order[i]);
                order.erase(order.begin() + i);
            }
        }
    }

    void invalidate(u64 id, SDL_Texture*& cur, SDL_Texture*& prev) {
        failedAt.erase(id);
        if (pending == id) pending = 0;
        auto it = textures.find(id);
        if (it == textures.end()) return;
        if (cur == it->second) cur = nullptr;
        if (prev == it->second) prev = nullptr;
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
        order.clear();
        failedAt.clear();
        pending = 0;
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
            SDL_WaitThread(thread, nullptr);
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
    gParticles.resize(45);
    for (auto& p : gParticles) p = {rnd(0, SCREEN_W), rnd(0, SCREEN_H), rnd(6, 24), rnd(3, 11), rnd(0, 6.28f)};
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
    if (gTheme) return;
    for (const auto& p : gParticles) {
        float tw = 0.45f + 0.55f * std::sin(gTime * 1.4f + p.phase * 3);
        int a = (int)(clampf(40 + 150 * tw, 0, 255) * alpha);
        glow(p.x, p.y, p.size, p.size, rgba(255, 205, 120, a));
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
    if (gTheme) {
        const SDL_Color top[3] = {{20, 92, 168, 255}, {160, 34, 48, 255}, {104, 48, 160, 255}};
        const SDL_Color bot[3] = {{4, 24, 70, 255}, {56, 6, 18, 255}, {30, 10, 60, 255}};
        gradientQuad(0, 0, SCREEN_W, SCREEN_H, top[gColor], top[gColor], bot[gColor], bot[gColor]);
        drawRibbon(430, 60, 4.0f, 0.5f, 110, rgba(255, 255, 255, 34));
        drawRibbon(480, 46, 5.5f, -0.35f, 70, rgba(255, 255, 255, 28));
        drawRibbon(540, 36, 3.5f, 0.25f, 130, rgba(255, 255, 255, 20));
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
    const int quiet = 3;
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
    if (depth > 16 || !*p) return v;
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
            v.arr.push_back(jsonParse(p, depth + 1));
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
    if (o->size() + s * n > 16 * 1024 * 1024) return 0;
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

    void search() {
        const std::string api = "https://www.steamgriddb.com/api/v2";
        std::string body;
        long code = httpGet(api + "/search/autocomplete/" + urlEncode(term), key, body, &cancel);
        if (code == 401) { error = "Chave do SteamGridDB inválida"; return; }
        if (code != 200) { error = "Sem conexão com o SteamGridDB"; return; }
        const char* p = body.c_str();
        JVal root = jsonParse(p);
        const JVal* data = root.get("data");
        if (!data || data->arr.empty() || !data->arr[0].get("id")) { error = "Jogo não encontrado. Use Y para buscar outro nome"; return; }
        std::string id = data->arr[0].get("id")->str;
        std::string url = api + (logo ? "/logos/game/" + id + "?mimes=image/png" : hero ? "/heroes/game/" + id + "?mimes=image/png,image/jpeg"
                                      : "/grids/game/" + id + "?dimensions=512x512,1024x1024&mimes=image/png,image/jpeg");
        if (httpGet(url, key, body, &cancel) != 200) { error = "Falha ao listar as imagens"; return; }
        p = body.c_str();
        JVal list = jsonParse(p);
        data = list.get("data");
        if (!data) return;
        for (const JVal& e : data->arr) {
            if (results.size() >= 20 || SDL_AtomicGet(&cancel)) break;
            const JVal *u = e.get("url"), *t = e.get("thumb");
            if (!u || !t) continue;
            std::string img;
            if (httpGet(t->str, "", img, &cancel) != 200) continue;
            ArtChoice a;
            a.source = u->str;
            a.surf = shrink(loadSurfaceFromMem(img.data(), img.size()), 420);
            if (a.surf) results.push_back(a);
        }
        if (results.empty()) error = "Nenhuma imagem disponível";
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
//  Discord: QR Code (CardsNX-style) + token + validacao real via libcurl
// ============================================================================
struct Discord {
    bool curlReady = false;
    bool richPresence = true;
    bool verifying = false;
    bool connected = false;
    bool hasCustomBridge = false;
    std::string token;
    std::string bridgeUrl;
    std::string username;
    std::string status = "Não conectado";
    QrCode qr;
    std::string qrText;

    SDL_Thread* thread = nullptr;
    SDL_mutex* mtx = nullptr;
    SDL_atomic_t done, cancel;
    // protegidos por mtx
    bool resOk = false;
    std::string resUser, resStatus, reqToken;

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

    void saveCfg() {
        writeTextFile(BASE_DIR "/discord_cfg.txt", richPresence ? "1\n" : "0\n");
    }

    void rebuildQr() {
        if (!bridgeUrl.empty()) {
            qrText = bridgeUrl;
            hasCustomBridge = true;
        } else {
            qrText = "https://discord.com/login";
            hasCustomBridge = false;
        }
        QrCode::encode(qrText, qr);
    }

    static int verifyRun(void* arg) {
        Discord* d = (Discord*)arg;
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1U << 1);
        std::string tok;
        SDL_LockMutex(d->mtx);
        tok = d->reqToken;
        SDL_UnlockMutex(d->mtx);

        bool ok = false;
        std::string user, msg = "Falha ao validar token";
        CURL* c = curl_easy_init();
        if (c && !tok.empty()) {
            std::string body;
            curl_slist* h = nullptr;
            h = curl_slist_append(h, ("Authorization: " + tok).c_str());
            h = curl_slist_append(h, "Accept: application/json");
            curl_easy_setopt(c, CURLOPT_URL, "https://discord.com/api/v9/users/@me");
            curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
            curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, memWrite);
            curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
            curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 5L);
            curl_easy_setopt(c, CURLOPT_TIMEOUT, 12L);
            curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(c, CURLOPT_USERAGENT, "PS5Launcher/2.0");
            curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, cancelCb);
            curl_easy_setopt(c, CURLOPT_XFERINFODATA, &d->cancel);
            long code = 0;
            CURLcode rc = curl_easy_perform(c);
            if (rc == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
            curl_easy_cleanup(c);
            curl_slist_free_all(h);

            if (code == 200) {
                const char* p = body.c_str();
                JVal root = jsonParse(p);
                const JVal* gn = root.get("global_name");
                const JVal* un = root.get("username");
                if (gn && !gn->str.empty() && gn->str != "null") user = gn->str;
                else if (un && !un->str.empty()) user = un->str;
                else user = "Discord";
                ok = true;
                msg = "Conectado como @" + (un && !un->str.empty() ? un->str : user);
            } else if (code == 401) {
                msg = "Token inválido ou expirado";
            } else if (rc != CURLE_OK) {
                msg = "Sem conexão com o Discord";
            } else {
                msg = format("Erro HTTP %ld ao conectar", code);
            }
        }
        SDL_LockMutex(d->mtx);
        d->resOk = ok;
        d->resUser = user;
        d->resStatus = msg;
        SDL_UnlockMutex(d->mtx);
        SDL_AtomicSet(&d->done, 1);
        return 0;
    }

    void startVerify() {
        if (!curlReady || token.empty() || thread) return;
        SDL_AtomicSet(&done, 0);
        SDL_AtomicSet(&cancel, 0);
        SDL_LockMutex(mtx);
        reqToken = token;
        SDL_UnlockMutex(mtx);
        verifying = true;
        status = "Validando conta no Discord...";
        thread = SDL_CreateThreadWithStackSize(verifyRun, "discord", 256 * 1024, this);
    }

    void init(bool curlOk) {
        curlReady = curlOk;
        mtx = SDL_CreateMutex();
        SDL_AtomicSet(&done, 0);
        SDL_AtomicSet(&cancel, 0);
        std::string cfg = readTrimmedFile(BASE_DIR "/discord_cfg.txt");
        if (cfg == "0") richPresence = false;
        token = readTrimmedFile(BASE_DIR "/discord_token.txt");
        bridgeUrl = readTrimmedFile(BASE_DIR "/discord_bridge.txt");
        rebuildQr();
        if (!token.empty()) {
            status = "Token salvo (pressione A para validar)";
            if (curlReady) startVerify();
        }
    }

    void setToken(const std::string& newTok) {
        token = newTok;
        while (!token.empty() && (token.back() == ' ' || token.back() == '\n' || token.back() == '\r')) token.pop_back();
        if (token.empty()) { disconnect(); return; }
        writeTextFile(BASE_DIR "/discord_token.txt", token + "\n");
        connected = false;
        username.clear();
        if (curlReady) startVerify();
        else status = "Token salvo (sem rede para validar)";
    }

    void disconnect() {
        if (thread) {
            SDL_AtomicSet(&cancel, 1);
            SDL_WaitThread(thread, nullptr);
            thread = nullptr;
        }
        verifying = false;
        connected = false;
        token.clear();
        username.clear();
        remove(BASE_DIR "/discord_token.txt");
        status = "Desconectado";
    }

    void poll() {
        if (!thread || !SDL_AtomicGet(&done)) return;
        SDL_WaitThread(thread, nullptr);
        thread = nullptr;
        verifying = false;
        SDL_LockMutex(mtx);
        connected = resOk;
        username = resUser;
        status = resStatus;
        SDL_UnlockMutex(mtx);
    }

    void shutdown() {
        if (thread) {
            SDL_AtomicSet(&cancel, 1);
            SDL_WaitThread(thread, nullptr);
            thread = nullptr;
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
    ACT_NONE, ACT_CLOSE, ACT_PLAY, ACT_SFX, ACT_MUSIC, ACT_CLEAR_CACHE, ACT_PROFILES, ACT_EXIT, ACT_SLEEP, ACT_SHUTDOWN,
    ACT_COVER, ACT_BACKGROUND, ACT_SRC_SGDB, ACT_SRC_LOCAL, ACT_RESTORE_ART, ACT_MOVE_TAB, ACT_MOVE_FIRST, ACT_RENAME,
    ACT_HIDE, ACT_UNHIDE_ALL, ACT_KEY, ACT_BRIGHTNESS, ACT_CONTROLLERS, ACT_NET, ACT_MII, ACT_NEWUSER, ACT_POWER, ACT_THEME, ACT_COLOR, ACT_LOGO,
    ACT_DISCORD
};

struct MenuItem { std::string label; Action action; int arg = 0; };
struct Menu {
    bool open = false;
    bool full = false;
    std::string title;
    std::vector<std::string> info;
    std::vector<MenuItem> items;
    int sel = 0;
};

struct App {
    bool running = true;
    bool locked = true;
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
    int artItem = -1;
    std::string toast;
    float toastTime = 0;
    float launchTime = 0;
    bool launchSent = false;
    float settingsAnim = 0.0f;
    float settingsEnter = 0.0f;
    bool discordOpen = false;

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
    app.menu.title = title;
    app.menu.info = info;
    app.menu.items = items;
    app.menu.sel = 0;
}

static void openPowerMenu() {
    openMenu("Energia", {}, {{"Modo de repouso", ACT_SLEEP}, {"Desligar o console", ACT_SHUTDOWN}, {"Fechar o launcher", ACT_EXIT}, {"Cancelar", ACT_CLOSE}});
}

static void openSettings() {
    openMenu("Configurações", {},
             {{gAudio.sfxOn ? "Efeitos sonoros: Ligados" : "Efeitos sonoros: Desligados", ACT_SFX},
              {gAudio.musicOn ? "Música ambiente: Ligada" : "Música ambiente: Desligada", ACT_MUSIC},
              {gTheme ? "Tema: PS4" : "Tema: PS5", ACT_THEME},
              {"Brilho da tela", ACT_BRIGHTNESS},
              {"Controles", ACT_CONTROLLERS},
              {"Status da rede", ACT_NET},
              {gDiscord.connected ? ("Discord: @" + gDiscord.username) : "Discord (QR / Conectar)", ACT_DISCORD},
              {"Editar Miis", ACT_MII},
              {"Adicionar usuário", ACT_NEWUSER},
              {"Energia", ACT_POWER},
              {sgdbKey().empty() ? "Chave do SteamGridDB: não definida" : "Chave do SteamGridDB: definida", ACT_KEY},
              {"Mostrar itens ocultos", ACT_UNHIDE_ALL},
              {"Limpar cache de wallpapers", ACT_CLEAR_CACHE},
              {"Trocar de usuário", ACT_PROFILES},
              {"Fechar o launcher", ACT_EXIT},
              {"Voltar", ACT_CLOSE}});
    if (gTheme) {
        const char* n[3] = {"Cor do fundo: Azul", "Cor do fundo: Vermelho", "Cor do fundo: Roxo"};
        app.menu.items.insert(app.menu.items.begin() + 3, {n[gColor], ACT_COLOR});
    }
    app.menu.full = true;
    app.settingsAnim = 0.0f;
    app.settingsEnter = 0.0f;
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
    char out[256] = {0};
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
        gAudio.setMusic(!gAudio.musicOn);
        app.showToast(gAudio.musicOn ? "Música ligada" : "Música desligada");
    } else if (g->kind == K_BREW) {
        std::string args = "\"" + g->path + "\"";
        if (envHasNextLoad() && R_SUCCEEDED(envSetNextLoad(g->path.c_str(), args.c_str()))) app.running = false;
        else app.showToast("Este modo não permite abrir homebrews");
    } else {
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

static void searchArt(const std::string& term) {
    std::string key = sgdbKey();
    if (!gWalls.netReady) { app.showToast("Rede indisponível"); return; }
    if (key.empty()) { app.showToast("Defina a chave do SteamGridDB nas Configurações"); return; }
    freeArt();
    app.picker = true;
    app.artSel = 0;
    gJob.apply = false;
    gJob.hero = app.artHero;
    gJob.logo = app.artLogo;
    gJob.key = key;
    gJob.term.clear();
    // remove simbolos de marca, que atrapalham a busca
    for (size_t i = 0; i < term.size(); i++) {
        if (term.compare(i, 3, "\xE2\x84\xA2") == 0) { i += 2; continue; }
        if (term.compare(i, 2, "\xC2\xAE") == 0 || term.compare(i, 2, "\xC2\xA9") == 0) { i += 1; continue; }
        gJob.term += term[i];
    }
    gJob.start();
}

static void localArt() {
    const std::string dir = BASE_DIR "/my-pictures";
    freeArt();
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
    SDL_Thread* thread = nullptr;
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

    u32 genOf(u64 id) const {
        auto it = itemGen.find(id);
        return it == itemGen.end() ? 0 : it->second;
    }

    static int run(void* arg) {
        Logos* l = (Logos*)arg;
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1U << 1);  // fora do nucleo da interface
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
        thread = SDL_CreateThreadWithStackSize(run, "logos", 256 * 1024, this);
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

    void request(u64 id) {
        if (!thread || cache.count(id)) return;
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
            if (cache.size() >= MAX) {  // descarta o usado ha mais tempo
                auto old = cache.begin();
                for (auto i = cache.begin(); i != cache.end(); ++i)
                    if (i->second.used < old->second.used) old = i;
                if (old->second.tex) SDL_DestroyTexture(old->second.tex);
                cache.erase(old);
            }
            cache[id] = {textureFromSurface(s), gFrame};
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
        if (it->second.tex) SDL_DestroyTexture(it->second.tex);
        cache.erase(it);
    }

    void shutdown() {
        if (thread) {
            SDL_LockMutex(mtx);
            quit = true;
            SDL_CondSignal(cond);
            SDL_UnlockMutex(mtx);
            SDL_WaitThread(thread, nullptr);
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
        if (cancelled || !gJob.error.empty()) {
            if (!cancelled) app.showToast(gJob.error);
            if (app.art.empty()) app.picker = false;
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

static void runAction(Action a, int arg) {
    Item* g = current();
    int sel = app.menu.sel;
    app.menu.open = false;
    switch (a) {
        case ACT_PLAY: launchGame(); break;
        case ACT_SFX: gAudio.sfxOn = !gAudio.sfxOn; saveConfig(); openSettings(); app.menu.sel = sel; break;
        case ACT_MUSIC: gAudio.setMusic(!gAudio.musicOn); saveConfig(); openSettings(); app.menu.sel = sel; break;
        case ACT_BRIGHTNESS:
            if (R_SUCCEEDED(lblInitialize())) {
                float b = 0.5f;
                lblGetCurrentBrightnessSetting(&b);
                b = b >= 0.99f ? 0.25f : std::min(1.0f, b + 0.25f);
                lblSetCurrentBrightnessSetting(b);
                lblExit();
                app.showToast(format("Brilho: %d%%", (int)(b * 100 + 0.5f)));
            }
            openSettings();
            app.menu.sel = sel;
            break;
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
            break;
        }
        case ACT_UNHIDE_ALL:
            for (Item& it : gItems) it.hidden = false;
            saveLayout();
            refreshView();
            break;
        case ACT_CLEAR_CACHE: clearCache(); app.showToast("Cache limpo"); break;
        case ACT_PROFILES: goProfiles(); break;
        case ACT_EXIT: app.running = false; break;
        case ACT_CONTROLLERS: {
            HidLaControllerSupportArg arg2;
            hidLaCreateControllerSupportArg(&arg2);
            arg2.hdr.player_count_min = 1;
            arg2.hdr.player_count_max = 4;
            arg2.hdr.enable_take_over_connection = 0;  // forca abrir a tela mesmo com controle ja conectado
            arg2.hdr.enable_left_justify = 1;
            arg2.hdr.enable_permit_joy_dual = 1;
            arg2.hdr.enable_single_mode = 0;
            HidLaControllerSupportResultInfo info;
            std::memset(&info, 0, sizeof(info));
            padConfigureInput(4, HidNpadStyleSet_NpadStandard);
            Result rc = hidLaShowControllerSupport(&info, &arg2);
            gInput.init();
            if (R_FAILED(rc)) {
                if (appletGetAppletType() == AppletType_LibraryApplet)
                    app.showToast("Abra em Title Override (segure R em um jogo) para usar Controles");
                else
                    app.showToast(format("Controles indisponível (0x%X)", rc));
            }
            break;
        }
        case ACT_DISCORD:
            app.discordOpen = true;
            gDiscord.rebuildQr();
            break;
        case ACT_MII: miiLaShowMiiEdit(MiiSpecialKeyCode_Normal); break;
        case ACT_NEWUSER:
            addUser();
            break;
        case ACT_POWER: openPowerMenu(); break;
        case ACT_COLOR:
            gColor = (gColor + 1) % 3;
            saveConfig();
            openSettings();
            app.menu.sel = sel;
            break;
        case ACT_THEME:
            gTheme = !gTheme;
            saveConfig();
            gAudio.loadSfx();
            app.grid = false;
            app.topSel = 0;
            setTab(gRecent.empty() && !gTheme ? 0 : -1);
            app.fade = 1.0f;
            app.enter = 0;
            break;
        case ACT_NET: {
            NifmInternetConnectionType type;
            NifmInternetConnectionStatus st;
            u32 bars = 0;
            std::string info = "Sem conexão";
            if (gNifmOk && R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &bars, &st)) && st == NifmInternetConnectionStatus_Connected)
                info = type == NifmInternetConnectionType_WiFi ? format("Wi-Fi conectado, sinal %u de 3", bars) : "Conectado por cabo";
            openMenu("Rede", {info}, {{"Fechar", ACT_CLOSE}});
            break;
        }
        case ACT_SLEEP: appletStartSleepSequence(true); break;
        case ACT_SHUTDOWN:
            if (R_SUCCEEDED(spsmInitialize())) {
                spsmShutdown(false);
                spsmExit();
            }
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
        default: break;
    }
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

static void runAction(Action a, int arg);

static void handleInput(u64 k) {
    bool left = k & HidNpadButton_AnyLeft, right = k & HidNpadButton_AnyRight;
    bool up = k & HidNpadButton_AnyUp, dn = k & HidNpadButton_AnyDown;
    bool a = k & HidNpadButton_A, b = k & HidNpadButton_B;

    if (app.locked) {
        if (k) { app.locked = false; app.fade = 1.0f; gAudio.play(SFX_SELECT); }
        return;
    }
    if (k & HidNpadButton_Plus) {
        app.running = false;
        return;
    }
    if (app.launchTime > 0) return;

    if (gJob.busy()) {
        if (b) SDL_AtomicSet(&gJob.cancel, 1);
        return;
    }
    if (app.discordOpen) {
        if (b || (k & HidNpadButton_ZL)) {
            app.discordOpen = false;
            gAudio.play(SFX_BACK);
        } else if (k & HidNpadButton_Y) {
            std::string tok = gDiscord.token;
            if (keyboard("Token do Discord (deixe vazio para cancelar)", tok, 160)) {
                gDiscord.setToken(tok);
                gAudio.play(SFX_SELECT);
            }
        } else if (k & HidNpadButton_X) {
            gDiscord.richPresence = !gDiscord.richPresence;
            gDiscord.saveCfg();
            gAudio.play(SFX_MOVE);
            app.showToast(gDiscord.richPresence ? "Discord Rich Presence ligado" : "Discord Rich Presence desligado");
        } else if (k & HidNpadButton_Minus) {
            if (!gDiscord.token.empty() || gDiscord.connected) {
                gDiscord.disconnect();
                gAudio.play(SFX_BACK);
                app.showToast("Discord desconectado");
            }
        } else if (a) {
            if (!gDiscord.token.empty() && !gDiscord.verifying) {
                gDiscord.startVerify();
                gAudio.play(SFX_SELECT);
            } else {
                gDiscord.rebuildQr();
                gAudio.play(SFX_MOVE);
            }
        }
        return;
    }
    if (app.menu.open) {
        int n = (int)app.menu.items.size();
        if (up && app.menu.sel > 0) { app.menu.sel--; gAudio.play(SFX_MOVE); }
        if (dn && app.menu.sel < n - 1) { app.menu.sel++; gAudio.play(SFX_MOVE); }
        if (b) { app.menu.open = false; gAudio.play(SFX_BACK); }
        else if (a && n) {
            MenuItem m = app.menu.items[app.menu.sel];
            if (m.action != ACT_PLAY) gAudio.play(m.action == ACT_CLOSE ? SFX_BACK : SFX_SELECT);
            runAction(m.action, m.arg);
        }
        return;
    }
    if (app.picker) {
        int n = (int)app.art.size(), cols = app.artHero ? 2 : 5;
        if (left && app.artSel > 0) { app.artSel--; gAudio.play(SFX_MOVE); }
        if (right && app.artSel < n - 1) { app.artSel++; gAudio.play(SFX_MOVE); }
        if (up && app.artSel >= cols) { app.artSel -= cols; gAudio.play(SFX_MOVE); }
        if (dn && app.artSel < n - 1) { app.artSel = std::min(n - 1, app.artSel + cols); gAudio.play(SFX_MOVE); }
        if (b) { app.picker = false; freeArt(); gAudio.play(SFX_BACK); }
        else if (a && n) { gAudio.play(SFX_SELECT); applyArt(); }
        else if ((k & HidNpadButton_Y) && app.artItem >= 0 && app.artItem < (int)gItems.size()) {
            std::string term = gItems[app.artItem].name;
            if (keyboard("Nome do jogo no SteamGridDB", term, 80)) searchArt(term);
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
                setTab(gRecent.empty() && !gTheme ? 0 : -1);
            }
        }
        return;
    }

    // ---- HOME ----
    if (k & HidNpadButton_ZL) {
        app.discordOpen = true;
        gDiscord.rebuildQr();
        gAudio.play(SFX_SELECT);
        return;
    }
    if (!gTheme && (k & HidNpadButton_L) && app.tab > -1) { setTab(app.tab - 1); gAudio.play(SFX_TAB); return; }
    if (!gTheme && (k & HidNpadButton_R) && app.tab < 2) { setTab(app.tab + 1); gAudio.play(SFX_TAB); return; }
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
        if (gTheme && app.tab >= 0) { gAudio.play(SFX_BACK); setTab(-1); }
        else app.focus = FOCUS_GAMES;
        return;
    }
    if ((k & HidNpadButton_X) && current()) {
        gAudio.play(SFX_SELECT);
        openOptions();
        return;
    }

    if (gTheme && app.focus == FOCUS_TOP) {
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
            if (dn && current() && current()->kind != K_LIBRARY && !gTheme) { app.focus = FOCUS_BUTTONS; app.buttonSel = 0; gAudio.play(SFX_MOVE); }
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
    app.profileAnim = approachf(app.profileAnim, (float)app.profileSel, 12, dt);
    app.gameAnim = approachf(app.gameAnim, (float)app.game, 14, dt);
    app.cardsAnim = approachf(app.cardsAnim, app.focus == FOCUS_CARDS ? 1.0f : 0.0f, 12, dt);
    app.parallax = approachf(app.parallax, 0, 4, dt);
    app.enter = approachf(app.enter, 1, 7, dt);
    if (app.menu.open && app.menu.full && !gTheme) {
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

    if (app.launchTime > 0) {
        app.launchTime += dt;
        Item* l = current();
        if (l && !app.launchSent && app.launchTime > 0.9f) {
            app.launchSent = true;
            Result rc = appletRequestLaunchApplication(l->id, nullptr);
            if (R_SUCCEEDED(rc)) addRecent(l->key);
            else {
                app.launchTime = 0;
                app.showToast(format("Não foi possível iniciar o jogo (0x%X)", rc));
            }
        }
        if (app.launchTime > 8.0f) {
            app.launchTime = 0;
            app.showToast("O sistema não iniciou o jogo");
        }
    }

    pollJob();
    gDiscord.poll();
    gLogos.poll();
    if (app.screen == SCR_HOME && !gTheme && !app.grid && current()) {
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
    gWalls.poll(app.bgCur, app.bgPrev);
    Item* g = current();
    SDL_Texture* want = nullptr;
    if (g) {
        app.selTime += dt;
        // espera a selecao estabilizar antes de buscar
        if (app.screen == SCR_HOME && !gTheme && app.selTime > 0.35f) gWalls.request(g->id);
        want = gWalls.get(g->id);
        // mantem o fundo anterior enquanto o novo carrega (evita o "pisca")
        if (!want) want = (app.bgCur && app.selTime < 0.5f && !gWalls.failedAt.count(g->id)) ? app.bgCur : g->blur;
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
static void drawBgLayer(SDL_Texture* t, float alpha, float offset) {
    if (!t || alpha <= 0) return;
    SDL_FRect uv = coverUV(t, SCREEN_W, SCREEN_H);
    int tw, th;
    SDL_QueryTexture(t, nullptr, nullptr, &tw, &th);
    SDL_Rect src = {(int)(uv.x * tw), (int)(uv.y * th), std::max(1, (int)(uv.w * tw)), std::max(1, (int)(uv.h * th))};
    float drift = std::sin(gTime * 0.18f) * 8.0f;
    SDL_FRect dst = {-48 + offset + drift, -27, SCREEN_W + 96, SCREEN_H + 54};
    SDL_SetTextureAlphaMod(t, (Uint8)(clampf(alpha, 0, 1) * 255));
    SDL_SetTextureColorMod(t, 255, 255, 255);
    SDL_RenderCopyF(gRen, t, &src, &dst);
    SDL_SetTextureAlphaMod(t, 255);
}

static void renderBackground() {
    if (gTheme) { drawAtmosphere(); return; }
    if (!app.bgCur || app.bgT < 1) drawAtmosphere();  // o wallpaper cobre a tela toda
    drawBgLayer(app.bgPrev, app.bgT < 1 ? 1.0f : 0.0f, app.parallax * 0.3f);
    drawBgLayer(app.bgCur, app.bgT, app.parallax);
    // degrades para contraste dos textos
    gradientQuad(0, 0, 820, SCREEN_H, rgba(4, 6, 14, 220), rgba(4, 6, 14, 0), rgba(4, 6, 14, 0), rgba(4, 6, 14, 220));
    gradientQuad(0, 0, SCREEN_W, 270, rgba(2, 3, 10, 195), rgba(2, 3, 10, 195), rgba(2, 3, 10, 0), rgba(2, 3, 10, 0));
    gradientQuad(0, 340, SCREEN_W, 380, rgba(2, 3, 10, 0), rgba(2, 3, 10, 0), rgba(2, 3, 10, 235), rgba(2, 3, 10, 235));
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
        static u32 battery = 0;
        if (SDL_GetTicks() >= gBatteryNext) {
            psmGetBatteryChargePercentage(&battery);
            gBatteryNext = SDL_GetTicks() + 5000;
        }
        drawText(format("%u%%", battery), 950, 30, 20, WHITE, 2);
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

    // etiqueta + nome, ao lado direito do card selecionado
    const Item& g = *current();
    float nx = anchor + big + 16;
    fillRounded({nx, 186, 42, 21}, 5, rgba(255, 255, 255, 240));
    drawText(g.kind == K_GAME ? "NSW" : g.kind == K_BREW ? "HB" : "APP", nx + 21, 187, 14, DARK, 1, true, false);
    drawText(ellipsize(g.name, 22, false, 760), nx + 54, 182, 22, WHITE);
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
    SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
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
    SDL_Texture* logo = nullptr;
    bool known = gLogos.get(g.id, logo);
    SDL_FRect box = {64, 330 + shift, 420, 150};
    if (logo) drawFit(logo, box, 255);
    else if (!known) drawText(ellipsize(g.name, 40, true, 620), box.x, box.y + 90, 40, WHITE, 0, true);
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
    drawText(ellipsize(g.publisher, 16, false, 380), c1.x + 20, c1.y + 82, 16, rgba(180, 188, 210, 220));
    drawText(g.kind == K_BREW ? std::string("Homebrew") : "Title ID: " + titleHex(g.id), c1.x + 20, c1.y + 108, 16, rgba(180, 188, 210, 220));

    renderCard(c2, app.focus == FOCUS_CARDS && app.cardSel == 1, "Galeria & Capturas");
    if (app.bgCur) {
        SDL_FRect th = {c2.x + 20, c2.y + 50, 164, 86};
        fillRounded(th, 10, WHITE, app.bgCur, coverUV(app.bgCur, th.w, th.h));
    }
    drawText("Abrir o Álbum", c2.x + 204, c2.y + 80, 17, rgba(200, 206, 226, 230));
}

static void shade(int a);

static void renderGrid() {
    if (!gTheme) {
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
        drawCard(gItems[gView[i]], r, gTheme ? 4 : 18, app.enter);
    }
    SDL_FRect h = {x0 + app.hx * step - 6, y0 + app.hy * step - 6, 162, 162};
    glowBorder(h, gTheme ? 6 : 22, 1.0f);
    drawCard(*current(), h, gTheme ? 6 : 22, 1.0f);
    drawText(ellipsize(current()->name, 26, true, 900), SCREEN_W / 2, 620, 26, WHITE, 1, true);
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
    drawText(ellipsize(gProfiles[app.activeProfile].name, 18, false, 220), 48, 28, 18, WHITE);
    drawText(clockText(), SCREEN_W - 48, 28, 22, WHITE, 2);
    if (gPsmOk) {
        static u32 battery = 0;
        if (SDL_GetTicks() >= gBatteryNext) {
            psmGetBatteryChargePercentage(&battery);
            gBatteryNext = SDL_GetTicks() + 5000;
        }
        drawText(format("%u%%", battery), SCREEN_W - 126, 30, 19, WHITE, 2);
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

static void renderHome() {
    if (!app.grid || gTheme) {
        renderBackground();
        drawParticles(0.25f);
    }
    if (!app.grid) {
        if (gTheme) renderTopPS4();
        else renderTopBar();
    }
    if (!current()) {
        drawText(std::string("Nada na aba ") + TAB_NAMES[app.tab + 1], SCREEN_W / 2, 320, 30, WHITE, 1);
        drawText("Use as opções de um item para movê-lo para cá", SCREEN_W / 2, 370, 20, rgba(200, 206, 226, 230), 1);
    } else if (app.grid) {
        renderGrid();
    } else if (gTheme) {
        renderClassic();
    } else {
        renderCarousel();
        renderDetails();
        drawHints({{GLYPH_A, "Selecionar"}, {GLYPH_X, "Opções"}, {GLYPH_ZL, "Discord"}, {GLYPH_Y, "Grade"}});
    }
}

// ============================================================================
//  Sobreposicoes
// ============================================================================
static void shade(int a) {
    SDL_Color c = rgba(0, 0, 0, a);
    gradientQuad(0, 0, SCREEN_W, SCREEN_H, c, c, c, c);
}

static void renderPicker() {
    shade(240);
    drawText(app.artLogo ? "Escolha o logo" : app.artHero ? "Escolha o fundo" : "Escolha a capa", 64, 36, 32, WHITE, 0, true);
    if (app.artItem >= 0 && app.artItem < (int)gItems.size())
        drawText(ellipsize(gItems[app.artItem].name, 20, false, 800), 64, 84, 20, rgba(190, 198, 220, 230));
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
    drawHints({{GLYPH_A, "Aplicar"}, {GLYPH_Y, "Buscar outro nome"}, {GLYPH_B, "Voltar"}});
}

static void renderOverlays() {
    if (app.albumPos >= 0) {
        shade(255);
        if (app.albumTex) SDL_RenderCopy(gRen, app.albumTex, nullptr, nullptr);
        drawText(format("%d / %d", app.albumPos + 1, (int)app.album.size()), 40, 678, 18, WHITE);
        drawHints({{GLYPH_B, "Voltar"}});
    }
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
    if (app.menu.open && app.menu.full && gTheme) {
        drawAtmosphere();
        const Menu& m = app.menu;
        iconGear(108, 66, WHITE);
        drawText(m.title, 140, 48, 32, WHITE);
        line(64, 108, SCREEN_W - 64, 108, 1.5f, rgba(255, 255, 255, 120));
        int first = std::max(0, m.sel - 8);
        for (int i = first; i < (int)m.items.size() && i < first + 9; i++) {
            SDL_FRect r = {160, 122.0f + (i - first) * 62, 960, 58};
            if (i == m.sel) {
                fillRounded(r, 2, rgba(255, 255, 255, 40));
                glowBorder(r, 2, 0.8f);
            }
            strokeRounded({r.x + 18, r.y + 15, 28, 28}, 4, 2, WHITE);
            drawText(m.items[i].label, r.x + 68, r.y + 15, 22, WHITE);
            line(r.x + 68, r.y + 59, r.x + r.w, r.y + 59, 1.0f, rgba(255, 255, 255, 45));
        }
        drawHints({{GLYPH_A, "Selecionar"}, {GLYPH_B, "Voltar"}});
    } else if (app.menu.open && app.menu.full) {
        // Tema PS5 — fiel ao layout, cores, feixe champagne e foco deslizante
        gradientQuad(0, 0, SCREEN_W, SCREEN_H,
                     rgba(16, 17, 29, 255), rgba(10, 12, 24, 255),
                     rgba(6, 7, 15, 255), rgba(12, 11, 18, 255));
        float breathe = 0.90f + 0.10f * std::sin(gTime * 0.65f);
        // Feixe de luz champagne descendo do topo centro-esquerdo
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

        drawText(m.title, 104, 48 + slideY * 0.5f, 34, withAlpha(WHITE, e), 0, false, false);

        const int visible = 6;
        int total = (int)m.items.size();
        int first = std::max(0, m.sel - (visible - 2));
        if (first + visible > total) first = std::max(0, total - visible);
        int count = std::min(visible, total - first);

        const float listX = 232.0f, listW = 816.0f, listY = 148.0f + slideY, rowH = 68.0f;
        // Moldura de foco retangular deslizante
        float fy = listY + app.settingsAnim * rowH;
        SDL_FRect focusRect = {listX, fy, listW, rowH};
        fillRounded(focusRect, 3.0f, rgba(255, 255, 255, (int)(11 * e)));
        // Brilho quente suave na borda inferior do item selecionado
        gradientQuad(listX + 24, fy + rowH - 22, listW - 48, 22,
                     rgba(225, 194, 168, 0), rgba(225, 194, 168, 0),
                     rgba(225, 194, 168, (int)(26 * e)), rgba(225, 194, 168, (int)(26 * e)));
        strokeRounded(focusRect, 3.0f, 1.5f, rgba(235, 238, 248, (int)(215 * e)));

        auto drawSettingIcon = [&](Action act, float ix, float iy, SDL_Color c) {
            switch (act) {
                case ACT_SFX: iconSpeaker(ix, iy, c, !gAudio.sfxOn); break;
                case ACT_MUSIC: iconMusicNote(ix, iy, c); break;
                case ACT_THEME:
                case ACT_COLOR: iconCube(ix, iy, c); break;
                case ACT_BRIGHTNESS: iconSun(ix, iy, c); break;
                case ACT_CONTROLLERS: iconSmallPad(ix, iy, c); break;
                case ACT_NET: iconWifi(ix, iy, c); break;
                case ACT_DISCORD: iconDiscord(ix, iy, c); break;
                case ACT_MII:
                case ACT_NEWUSER:
                case ACT_PROFILES: iconUserBadge(ix, iy, c); break;
                case ACT_POWER:
                case ACT_EXIT: iconPower(ix, iy, c); break;
                case ACT_KEY: iconKey(ix, iy, c); break;
                case ACT_CLEAR_CACHE:
                case ACT_UNHIDE_ALL: iconStorage(ix, iy, c); break;
                case ACT_CLOSE: iconBook(ix, iy, c); break;
                default: iconGear(ix, iy, c); break;
            }
        };

        for (int idx = 0; idx < count; idx++) {
            int i = first + idx;
            bool sel = (i == m.sel);
            float ry = listY + idx * rowH;
            SDL_Color ic = rgba(255, 255, 255, (int)((sel ? 255 : 225) * e));
            drawSettingIcon(m.items[i].action, listX + 30.0f, ry + rowH * 0.5f, ic);
            drawText(m.items[i].label, listX + 64.0f, ry + 20.0f, 21,
                     rgba(255, 255, 255, (int)((sel ? 255 : 230) * e)), 0, false, false);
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
    if (app.discordOpen) {
        shade(205);
        SDL_FRect card = {190, 96, 900, 520};
        fillRounded(card, 22, rgba(20, 22, 34, 250));
        strokeRounded(card, 22, 1.5f, rgba(114, 137, 218, 130));
        iconDiscord(card.x + 56, card.y + 52, rgba(114, 137, 218, 255));
        drawText("Discord", card.x + 86, card.y + 34, 30, WHITE, 0, true, false);
        drawText("Escaneie o QR Code ou conecte com seu token", card.x + 86, card.y + 72, 17, rgba(190, 198, 222, 220), 0, false, false);

        // QR Code a esquerda
        drawQr(gDiscord.qr, card.x + 48, card.y + 126, 280);
        drawText(gDiscord.hasCustomBridge ? "Bridge Remote Auth configurada" : "discord.com/login (padrão)",
                 card.x + 188, card.y + 422, 15, rgba(175, 184, 210, 210), 1, false, false);

        // Painel de status e opcoes a direita
        float rx = card.x + 368, rw = 484;
        fillRounded({rx, card.y + 126, rw, 108}, 14, rgba(255, 255, 255, 12));
        strokeRounded({rx, card.y + 126, rw, 108}, 14, 1.0f, rgba(255, 255, 255, 28));
        SDL_Color dotCol = gDiscord.connected ? rgba(67, 181, 129, 255)
                         : gDiscord.verifying ? rgba(250, 168, 26, 255)
                                              : rgba(160, 168, 190, 200);
        fillCircle(rx + 28, card.y + 160, 7, dotCol);
        drawText(gDiscord.connected ? "Conta conectada" : gDiscord.verifying ? "Conectando..." : "Aguardando conexão",
                 rx + 46, card.y + 148, 20, WHITE, 0, true, false);
        drawText(ellipsize(gDiscord.status, 17, false, (int)rw - 44), rx + 24, card.y + 184, 17, rgba(205, 212, 232, 230), 0, false, false);

        fillRounded({rx, card.y + 252, rw, 56}, 12, rgba(255, 255, 255, 10));
        drawText("Rich Presence (status de jogo)", rx + 20, card.y + 267, 18, WHITE, 0, false, false);
        drawText(gDiscord.richPresence ? "Ligado" : "Desligado", rx + rw - 20, card.y + 267, 18,
                 gDiscord.richPresence ? rgba(87, 242, 135, 255) : rgba(180, 186, 205, 210), 2, true, false);

        drawText("Para QR com login automático sem token, grave a URL", rx, card.y + 332, 15, rgba(168, 176, 200, 210), 0, false, false);
        drawText("da sua bridge em sdmc:/switch/ps5-launcher/discord_bridge.txt", rx, card.y + 354, 15, rgba(168, 176, 200, 210), 0, false, false);
        drawText("ou pressione Y para colar seu token diretamente.", rx, card.y + 376, 15, rgba(168, 176, 200, 210), 0, false, false);

        drawText("[A] Validar  •  [Y] Token  •  [X] Rich Presence  •  [-] Sair",
                 rx, card.y + 422, 15, rgba(220, 226, 242, 235), 0, false, false);
        drawHints({{GLYPH_A, "Validar"}, {GLYPH_Y, "Inserir token"}, {GLYPH_X, "Rich Presence"}, {GLYPH_B, "Fechar"}});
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
        if (gTheme) {
            drawAtmosphere();
            float w = 236 + 120 * clampf(app.launchTime / 0.9f, 0, 1);
            drawCard(g, {(SCREEN_W - w) / 2, (SCREEN_H - w) / 2, w, w}, 3, 1.0f);
        }
        SDL_Texture* t = gTheme ? nullptr : gWalls.get(g.id) ? gWalls.get(g.id) : g.blur;
        float k = clampf(app.launchTime / 0.9f, 0, 1);
        if (!gTheme) shade((int)(clampf(k * 3, 0, 1) * 255));
        if (t) {
            float z = 1.0f + 0.08f * k * k;
            SDL_FRect r = {SCREEN_W * (1 - z) / 2, SCREEN_H * (1 - z) / 2, SCREEN_W * z, SCREEN_H * z};
            fillRounded(r, 0.5f, rgba(255, 255, 255, (int)(255 * clampf(k * 2, 0, 1))), t, coverUV(t, SCREEN_W, SCREEN_H));
        }
    }
    if (app.fade > 0) shade((int)(app.fade * app.fade * 255));
}

static void renderLock() {
    drawAtmosphere();
    drawParticles(1.0f);
    drawText(clockText(), SCREEN_W - 48, 34, 26, WHITE, 2);
    drawText("Pressione qualquer botão no seu controle.", SCREEN_W / 2, 150, 24, WHITE, 1);
    float pulse = 0.5f + 0.5f * std::sin(gTime * 2.2f);
    glow(SCREEN_W / 2, 396, 260, 260, rgba(200, 215, 255, (int)(50 + 50 * pulse)));
    strokeCircle(SCREEN_W / 2, 396, 68 + 3 * pulse, 2.5f, rgba(255, 255, 255, 220));
    fillCircle(SCREEN_W / 2, 396, 42, WHITE);
    iconPad(SCREEN_W / 2, 396, DARK);
    if (app.fade > 0) shade((int)(app.fade * app.fade * 255));
}

static void onApplet(AppletHookType hook, void*) {
    if (hook == AppletHookType_OnResume) {
        app.locked = true;
        gPlayTimeGen++;
        gBatteryNext = 0;
    }
}

static void loadingScreen(int count) {
    if (count % 4 != 0) return;
    gFrame++;
    SDL_SetRenderDrawColor(gRen, 4, 5, 12, 255);
    SDL_RenderClear(gRen);
    drawText(format("Carregando biblioteca... %d", count), SCREEN_W / 2, 346, 24, WHITE, 1);
    SDL_RenderPresent(gRen);
    appletMainLoop();
}

// ============================================================================
//  main
// ============================================================================
int main(int argc, char** argv) {
    bool romfsOk = R_SUCCEEDED(romfsInit());
    bool plOk = R_SUCCEEDED(plInitialize(PlServiceType_User));
    gNsOk = R_SUCCEEDED(nsInitialize());
    gNifmOk = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    gPsmOk = R_SUCCEEDED(psmInitialize());
    gAccOk = R_SUCCEEDED(accountInitialize(AccountServiceType_System));
    gPdmOk = R_SUCCEEDED(pdmqryInitialize());
    bool sockets = R_SUCCEEDED(socketInitializeDefault());
    bool curlOk = sockets && curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;

    mkdir("sdmc:/switch", 0777);
    mkdir(BASE_DIR, 0777);
    mkdir(MEDIA_DIR, 0777);
    mkdir(CACHE_DIR, 0777);
    mkdir(BASE_DIR "/sfx", 0777);
    mkdir(BASE_DIR "/sfx/ps4", 0777);
    mkdir(BASE_DIR "/sfx/ps5", 0777);
    mkdir(BASE_DIR "/my-pictures", 0777);

    bool ok = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) == 0;
    if (ok) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
        int imgFlags = IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG | IMG_INIT_WEBP);
        gWebpOk = (imgFlags & IMG_INIT_WEBP) != 0;
        TTF_Init();
        Mix_Init(MIX_INIT_OGG);
        gWindow = SDL_CreateWindow("PS5Launcher", 0, 0, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
        if (gWindow) gRen = SDL_CreateRenderer(gWindow, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        ok = gRen && plOk && R_SUCCEEDED(plGetSharedFontByType(&gFontData, PlSharedFontType_Standard));
    }

    if (ok) {
        SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
        srand((unsigned)time(nullptr));
        PlFontData ext;
        if (plOk && R_SUCCEEDED(plGetSharedFontByType(&ext, PlSharedFontType_NintendoExt)))
            gExtFont = TTF_OpenFontRW(SDL_RWFromConstMem(ext.address, (int)ext.size), 1, 22);
        createGlow();
        initParticles();
        loadingScreen(0);
        loadProfiles();
        clampActiveProfile();
        loadGames(loadingScreen);
        loadHomebrews(argc > 0 ? argv[0] : "", loadingScreen);
        addSystem(K_ALBUM, "sys:album", "Álbum", 0xFF00000000000001ULL);
        addSystem(K_MUSIC, "sys:music", "Música", 0xFF00000000000002ULL);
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
        gAudio.init();
        gLogos.init();
        static AppletHookCookie cookie;
        appletHook(&cookie, onApplet, nullptr);
        gWalls.init(curlOk);
        gDiscord.init(curlOk);

        gInput.init();
        Uint64 last = SDL_GetPerformanceCounter();
        const double freq = (double)SDL_GetPerformanceFrequency();

        while (app.running && appletMainLoop()) {
            Uint64 now = SDL_GetPerformanceCounter();
            float dt = clampf((float)((now - last) / freq), 0.0f, 0.1f);
            last = now;
            gFrame++;

            SDL_Event e;
            while (SDL_PollEvent(&e))
                if (e.type == SDL_QUIT) app.running = false;

            gInput.update(dt);
            handleInput(gInput.down);
            update(dt);

            SDL_SetRenderDrawColor(gRen, 0, 0, 0, 255);
            SDL_RenderClear(gRen);
            if (app.locked) renderLock();
            else {
                if (app.screen == SCR_PROFILES) renderProfiles();
                else renderHome();
                renderOverlays();
            }
            SDL_RenderPresent(gRen);

        }
    }

    // ---- limpeza ----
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
    if (gGlow) SDL_DestroyTexture(gGlow);
    if (gRen) SDL_DestroyRenderer(gRen);
    if (gWindow) SDL_DestroyWindow(gWindow);
    Mix_Quit();
    TTF_Quit();
    IMG_Quit();
    SDL_Quit();

    if (curlOk) curl_global_cleanup();
    if (sockets) socketExit();
    if (gPdmOk) pdmqryExit();
    if (gAccOk) accountExit();
    if (gNsOk) nsExit();
    if (gNifmOk) nifmExit();
    if (gPsmOk) psmExit();
    if (plOk) plExit();
    if (romfsOk) romfsExit();
    return 0;
}
