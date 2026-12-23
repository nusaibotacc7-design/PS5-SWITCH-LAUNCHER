// PS5Launcher - source/main.cpp
// Launcher homebrew para Nintendo Switch (1280x720 @ 60 FPS)
// libnx + SDL2 + SDL2_image + SDL2_ttf + SDL2_mixer + libcurl

#include <switch.h>
#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>
#include <SDL_mixer.h>
#include <curl/curl.h>
#include <zlib.h>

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
static const SDL_Color GOLD  = {255, 205, 120, 255};

// ============================================================================
//  Utilidades
// ============================================================================
static SDL_Window*   gWindow = nullptr;
static SDL_Renderer* gRen = nullptr;
static float         gTime = 0.0f;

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

// ============================================================================
//  Primitivas de desenho (cantos arredondados reais com anti-aliasing)
// ============================================================================
static void roundedPath(const SDL_FRect& r, float rad, std::vector<SDL_FPoint>& pts, std::vector<SDL_FPoint>& nrm) {
    rad = clampf(rad, 0.5f, std::min(r.w, r.h) * 0.5f);
    const int seg = rad > 30 ? 24 : 10;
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
    for (int i = 4; i >= 1; i--) {
        float e = 3.0f + i * 2.0f;
        SDL_FRect g = {r.x - e, r.y - e, r.w + e * 2, r.h + e * 2};
        strokeRounded(g, rad + e, 2.0f, rgba(190, 215, 255, (int)((34 - i * 7) * (0.4f + pulse) * alpha)));
    }
    SDL_FRect b = {r.x - 4, r.y - 4, r.w + 8, r.h + 8};
    strokeRounded(b, rad + 4, 2.5f, rgba(255, 255, 255, (int)((180 + 75 * pulse) * alpha)));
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
    int w = 0, h = 0;
    TTF_Font* f = font(size, bold);
    if (f) TTF_SizeUTF8(f, s.c_str(), &w, &h);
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

    struct Note { float freq, start, dur, amp, decay; };

    void synth(std::vector<Sint16>& out, float length, const std::vector<Note>& notes) {
        int frames = (int)(length * rate);
        std::vector<float> mix(frames, 0.0f);
        for (const Note& n : notes) {
            int s0 = (int)(n.start * rate);
            int len = (int)(n.dur * rate);
            for (int i = 0; i < len && s0 + i < frames; i++) {
                float t = (float)i / rate;
                float env = std::min(1.0f, t / 0.004f) * std::exp(-t * n.decay) * std::min(1.0f, (n.dur - t) / 0.02f);
                float w = 2 * PI_F * n.freq * t;
                // fundamental + parciais suaves = timbre "vitreo"
                float s = std::sin(w) + 0.28f * std::sin(w * 2.0f) * std::exp(-t * n.decay) + 0.12f * std::sin(w * 2.76f) * std::exp(-t * n.decay * 2);
                mix[s0 + i] += s * env * n.amp;
            }
        }
        // eco curto para dar ambiencia
        int delay = (int)(0.055f * rate);
        for (int i = delay; i < frames; i++) mix[i] += mix[i - delay] * 0.22f;
        out.resize(frames * channels);
        for (int i = 0; i < frames; i++) {
            Sint16 v = (Sint16)(clampf(mix[i], -1, 1) * 32000);
            for (int c = 0; c < channels; c++) out[i * channels + c] = v;
        }
    }

    // Pad ambiente em loop perfeito (frequencias com ciclos inteiros)
    void synthAmbient() {
        const float len = 12.0f;
        int frames = (int)(len * rate);
        ambientPcm.resize(frames * channels);
        const float base[5] = {110.0f, 164.81f, 220.0f, 277.18f, 329.63f};
        float f[5];
        for (int k = 0; k < 5; k++) f[k] = std::round(base[k] * len) / len;
        for (int i = 0; i < frames; i++) {
            float t = (float)i / rate;
            for (int c = 0; c < channels; c++) {
                float s = 0;
                for (int k = 0; k < 5; k++) {
                    float lfo = 0.6f + 0.4f * std::sin(2 * PI_F * t * (k + 1) / len + k * 1.7f + c * 0.9f);
                    s += std::sin(2 * PI_F * f[k] * t) * lfo * (0.05f - k * 0.007f);
                }
                ambientPcm[i * channels + c] = (Sint16)(clampf(s, -1, 1) * 32000);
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

    void init() {
        if (Mix_OpenAudio(48000, AUDIO_S16SYS, 2, 1024) != 0) return;
        ok = true;
        Uint16 fmt = 0;
        Mix_QuerySpec(&rate, &fmt, &channels);
        Mix_AllocateChannels(8);
        Mix_ReserveChannels(1);
        const char* names[SFX_COUNT] = {"move.wav", "select.wav", "back.wav", "tab.wav"};
        for (int i = 0; i < SFX_COUNT; i++) {
            std::string p = findSfx(names[i]);
            if (!p.empty()) chunk[i] = Mix_LoadWAV(p.c_str());
        }
        bool s16 = fmt == AUDIO_S16SYS;
        if (s16) {
            if (!chunk[SFX_MOVE]) synth(pcm[SFX_MOVE], 0.14f, {{1760, 0, 0.11f, 0.16f, 38}, {2637, 0.006f, 0.09f, 0.07f, 50}});
            if (!chunk[SFX_SELECT]) synth(pcm[SFX_SELECT], 0.65f, {{523.25f, 0, 0.5f, 0.14f, 7}, {659.25f, 0.03f, 0.5f, 0.13f, 7}, {783.99f, 0.06f, 0.5f, 0.12f, 7}, {1046.5f, 0.09f, 0.52f, 0.11f, 8}});
            if (!chunk[SFX_BACK]) synth(pcm[SFX_BACK], 0.3f, {{392.0f, 0, 0.18f, 0.2f, 16}, {261.63f, 0.05f, 0.22f, 0.22f, 14}});
            if (!chunk[SFX_TAB]) synth(pcm[SFX_TAB], 0.35f, {{880, 0, 0.2f, 0.11f, 16}, {1318.5f, 0.05f, 0.24f, 0.11f, 14}});
            for (int i = 0; i < SFX_COUNT; i++)
                if (!chunk[i] && !pcm[i].empty())
                    chunk[i] = Mix_QuickLoad_RAW((Uint8*)pcm[i].data(), (Uint32)(pcm[i].size() * sizeof(Sint16)));
        }
        std::string bgm = findSfx("bgm.ogg");
        if (!bgm.empty()) music = Mix_LoadMUS(bgm.c_str());
        if (!music && s16) {
            synthAmbient();
            ambient = Mix_QuickLoad_RAW((Uint8*)ambientPcm.data(), (Uint32)(ambientPcm.size() * sizeof(Sint16)));
        }
        setMusic(true);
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

struct Game {
    u64 id = 0;
    std::string name, publisher, version;
    SDL_Texture* icon = nullptr;
    SDL_Texture* blur = nullptr;  // fundo de reserva gerado a partir do icone
};

static std::vector<Profile> gProfiles;
static std::vector<Game> gGames;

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
    if (R_SUCCEEDED(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &total))) {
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
                if (R_SUCCEEDED(accountProfileLoadImage(&ap, buf.data(), size, &out))) {
                    SDL_Surface* s = IMG_Load_RW(SDL_RWFromMem(buf.data(), (int)out), 1);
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

// Nome/publicadora, inclusive titulos com NACP comprimido (firmware 21+)
static void readTitle(NacpStruct& nacp, std::string& name, std::string& author) {
    std::vector<NacpLanguageEntry> buf;
    NacpLanguageEntry* e = nullptr;
    if (nacp.titles_data_format == 1) {
        buf.resize(32);
        std::memset(buf.data(), 0, buf.size() * sizeof(NacpLanguageEntry));
        z_stream z;
        std::memset(&z, 0, sizeof(z));
        if (inflateInit2(&z, -15) == Z_OK) {
            z.next_in = nacp.lang_data.compressed_data.buffer;
            z.avail_in = std::min<u32>(nacp.lang_data.compressed_data.buffer_size, sizeof(nacp.lang_data.compressed_data.buffer));
            z.next_out = (Bytef*)buf.data();
            z.avail_out = (uInt)(buf.size() * sizeof(NacpLanguageEntry));
            inflate(&z, Z_FINISH);
            inflateEnd(&z);
        }
        const int pref[4] = {15, 10, 0, 1};  // PT-BR, PT, EN-US, EN-GB
        for (int i = 0; i < 4 && !e; i++)
            if (buf[pref[i]].name[0]) e = &buf[pref[i]];
        for (int i = 0; i < 32 && !e; i++)
            if (buf[i].name[0]) e = &buf[i];
    } else if (R_FAILED(nacpGetLanguageEntry(&nacp, &e))) {
        e = nullptr;
    }
    if (e) {
        name = std::string(e->name, strnlen(e->name, sizeof(e->name)));
        author = std::string(e->author, strnlen(e->author, sizeof(e->author)));
    }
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

static void loadGames(void (*progress)(int)) {
    NsApplicationControlData* ctl = (NsApplicationControlData*)std::malloc(sizeof(NsApplicationControlData));
    if (!ctl) return;
    NsApplicationRecord records[32];
    s32 offset = 0, count = 0;
    while (R_SUCCEEDED(nsListApplicationRecord(records, 32, offset, &count)) && count > 0) {
        for (s32 i = 0; i < count; i++) {
            Game g;
            g.id = records[i].application_id;
            u64 size = 0;
            std::memset(ctl, 0, sizeof(*ctl));
            SDL_Surface* icon = nullptr;
            if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, g.id, ctl, sizeof(*ctl), &size)) && size >= sizeof(ctl->nacp)) {
                readTitle(ctl->nacp, g.name, g.publisher);
                g.version = std::string(ctl->nacp.display_version, strnlen(ctl->nacp.display_version, sizeof(ctl->nacp.display_version)));
                size_t iconSize = std::min((size_t)(size - sizeof(ctl->nacp)), sizeof(ctl->icon));
                if (iconSize > 0) icon = IMG_Load_RW(SDL_RWFromMem(ctl->icon, (int)iconSize), 1);
            }
            if (g.name.empty()) g.name = titleHex(g.id);
            if (g.publisher.empty()) g.publisher = "Nintendo Switch";
            // capa local tem prioridade sobre o icone oficial
            std::string cover = std::string(MEDIA_DIR "/") + titleHex(g.id) + "/cover.png";
            if (fileExists(cover)) {
                SDL_Surface* c = IMG_Load(cover.c_str());
                if (c) {
                    if (icon) SDL_FreeSurface(icon);
                    icon = c;
                }
            }
            if (icon) {
                g.icon = textureFromSurface(icon);
                g.blur = makeBlur(icon);
                SDL_FreeSurface(icon);
            }
            gGames.push_back(g);
            if (progress) progress((int)gGames.size());
        }
        offset += count;
    }
    std::free(ctl);
}

// recorte central (cover) para preencher um destino sem distorcer
static SDL_FRect coverUV(SDL_Texture* t, float dstW, float dstH) {
    SDL_FRect uv = {0, 0, 1, 1};
    int w = 0, h = 0;
    if (!t || SDL_QueryTexture(t, nullptr, nullptr, &w, &h) != 0 || w <= 0 || h <= 0) return uv;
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
        if (!netReady) return false;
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

        // confere se realmente e uma imagem (JPEG ou PNG)
        bool valid = false;
        if (res == CURLE_OK) {
            FILE* r = fopen(tmp.c_str(), "rb");
            if (r) {
                unsigned char m[4] = {0};
                if (fread(m, 1, 4, r) == 4)
                    valid = (m[0] == 0xFF && m[1] == 0xD8) || (m[0] == 0x89 && m[1] == 'P' && m[2] == 'N' && m[3] == 'G');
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
        if (!conv || (conv->w <= 1280 && conv->h <= 720)) return conv;
        float k = std::max(1280.0f / conv->w, 720.0f / conv->h);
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
        std::string local = std::string(MEDIA_DIR "/") + hex;
        const std::string locals[3] = {local + "/bg.png", local + "/bg.jpg", local + "/bg.jpeg"};
        for (const std::string& p : locals)
            if (fileExists(p)) {
                SDL_Surface* s = loadScaled(p);
                if (s) return s;
            }
        std::string cache = std::string(CACHE_DIR "/") + hex + "_bg.jpg";
        if (!force && fileExists(cache)) {
            SDL_Surface* s = loadScaled(cache);
            if (s) return s;
            remove(cache.c_str());  // cache corrompido
        }
        if (download(id, cache)) return loadScaled(cache);
        return fileExists(cache) ? loadScaled(cache) : nullptr;
    }

    static int run(void* arg) {
        Wallpapers* w = (Wallpapers*)arg;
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
            for (size_t i = 0; order.size() > 6 && i < order.size();) {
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
    gParticles.resize(110);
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
    for (const auto& p : gParticles) {
        float tw = 0.45f + 0.55f * std::sin(gTime * 1.4f + p.phase * 3);
        int a = (int)(clampf(40 + 150 * tw, 0, 255) * alpha);
        glow(p.x, p.y, p.size, p.size, rgba(255, 205, 120, a));
    }
}

static void drawRibbon(float baseY, float amp, float freq, float speed, float thick, SDL_Color col) {
    const int N = 80;
    std::vector<SDL_Vertex> v;
    std::vector<int> idx;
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
static void iconPad(float x, float y, SDL_Color c) {
    SDL_FRect body = {x - 24, y - 11, 48, 21};
    fillRounded(body, 10, c);
    fillCircle(x - 17, y + 6, 8, c);
    fillCircle(x + 17, y + 6, 8, c);
    SDL_Color d = rgba(20, 20, 32, c.a);
    line(x - 17, y - 2, x - 9, y - 2, 2.6f, d);
    line(x - 13, y - 6, x - 13, y + 2, 2.6f, d);
    fillCircle(x + 13, y - 6, 1.8f, d);
    fillCircle(x + 13, y + 2, 1.8f, d);
    fillCircle(x + 9, y - 2, 1.8f, d);
    fillCircle(x + 17, y - 2, 1.8f, d);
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
    time_t now = time(nullptr);
    struct tm* t = localtime(&now);
    return t ? format("%02d:%02d", t->tm_hour, t->tm_min) : "--:--";
}

// ============================================================================
//  Estado do aplicativo
// ============================================================================
enum Screen { SCR_PROFILES, SCR_HOME };
enum Focus { FOCUS_TOP, FOCUS_GAMES, FOCUS_BUTTONS, FOCUS_CARDS };
enum Action { ACT_NONE, ACT_CLOSE, ACT_PLAY, ACT_REDOWNLOAD, ACT_SFX, ACT_MUSIC, ACT_CLEAR_CACHE, ACT_PROFILES, ACT_EXIT, ACT_SLEEP, ACT_SHUTDOWN };

struct MenuItem { std::string label; Action action; };
struct Menu {
    bool open = false;
    std::string title;
    std::vector<std::string> info;
    std::vector<MenuItem> items;
    int sel = 0;
};

struct App {
    bool running = true;
    Screen screen = SCR_PROFILES;
    Focus focus = FOCUS_GAMES;
    int profileSel = 1;  // 0 = botao adicionar
    int activeProfile = 0;
    bool powerFocus = false;
    int tab = 0;
    int game = 0;
    int topSel = 0;     // 0 lupa, 1 engrenagem, 2 avatar
    int buttonSel = 0;  // 0 jogar, 1 "..."
    int cardSel = 0;
    int mediaSel = 0;
    float profileAnim = 1, gameAnim = 0, tabAnim = 0, cardsAnim = 0;
    float fade = 1.0f;
    float selTime = 0;
    float parallax = 0;
    float bgT = 1.0f;
    SDL_Texture* bgCur = nullptr;
    SDL_Texture* bgPrev = nullptr;
    Menu menu;
    bool viewer = false;
    std::string toast;
    float toastTime = 0;
    float launchTime = 0;

    void showToast(const std::string& s) {
        toast = s;
        toastTime = 3.0f;
    }
};
static App app;

static void openMenu(const std::string& title, const std::vector<std::string>& info, const std::vector<MenuItem>& items) {
    app.menu.open = true;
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
              {"Limpar cache de wallpapers", ACT_CLEAR_CACHE},
              {"Trocar de usuário", ACT_PROFILES},
              {"Fechar o launcher", ACT_EXIT},
              {"Voltar", ACT_CLOSE}});
}

static void launchGame() {
    if (gGames.empty() || app.launchTime > 0) return;
    gAudio.play(SFX_SELECT);
    Result rc = appletRequestLaunchApplication(gGames[app.game].id, nullptr);
    if (R_SUCCEEDED(rc)) app.launchTime = 0.001f;
    else app.showToast(format("Não foi possível iniciar o jogo (0x%X)", rc));
}

static void clearCache() {
    DIR* d = opendir(CACHE_DIR);
    if (!d) return;
    std::vector<std::string> files;
    while (dirent* e = readdir(d))
        if (strstr(e->d_name, "_bg.jpg")) files.push_back(std::string(CACHE_DIR "/") + e->d_name);
    closedir(d);
    for (auto& f : files) remove(f.c_str());
    gWalls.failedAt.clear();
}

static void goProfiles() {
    app.screen = SCR_PROFILES;
    app.powerFocus = false;
    app.profileSel = app.activeProfile + 1;
    app.fade = 1.0f;
}

static void selectGame(int idx) {
    if (idx < 0 || idx >= (int)gGames.size() || idx == app.game) return;
    app.parallax = idx > app.game ? 36.0f : -36.0f;
    app.game = idx;
    app.selTime = 0;
    gAudio.play(SFX_MOVE);
}

static void searchGame() {
    SwkbdConfig kbd;
    char out[128] = {0};
    if (R_FAILED(swkbdCreate(&kbd, 0))) return;
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetGuideText(&kbd, "Nome do jogo");
    Result rc = swkbdShow(&kbd, out, sizeof(out));
    swkbdClose(&kbd);
    if (R_FAILED(rc) || !out[0]) return;
    auto lower = [](std::string s) {
        for (auto& c : s)
            if (c >= 'A' && c <= 'Z') c += 32;
        return s;
    };
    std::string q = lower(out);
    for (size_t i = 0; i < gGames.size(); i++)
        if (lower(gGames[i].name).find(q) != std::string::npos) {
            app.tab = 0;
            app.focus = FOCUS_GAMES;
            selectGame((int)i);
            return;
        }
    app.showToast("Nenhum jogo encontrado");
}

static void runAction(Action a) {
    switch (a) {
        case ACT_CLOSE: app.menu.open = false; break;
        case ACT_PLAY: app.menu.open = false; launchGame(); break;
        case ACT_REDOWNLOAD:
            app.menu.open = false;
            if (!gGames.empty()) {
                gWalls.request(gGames[app.game].id, true);
                app.showToast("Buscando wallpaper...");
            }
            break;
        case ACT_SFX: {
            int s = app.menu.sel;
            gAudio.sfxOn = !gAudio.sfxOn;
            openSettings();
            app.menu.sel = s;
            break;
        }
        case ACT_MUSIC: {
            int s = app.menu.sel;
            gAudio.setMusic(!gAudio.musicOn);
            openSettings();
            app.menu.sel = s;
            break;
        }
        case ACT_CLEAR_CACHE:
            clearCache();
            app.menu.open = false;
            app.showToast("Cache limpo");
            break;
        case ACT_PROFILES: app.menu.open = false; goProfiles(); break;
        case ACT_EXIT: app.running = false; break;
        case ACT_SLEEP: app.menu.open = false; appletStartSleepSequence(true); break;
        case ACT_SHUTDOWN:
            app.menu.open = false;
            if (R_SUCCEEDED(spsmInitialize())) {
                spsmShutdown(false);
                spsmExit();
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

static void handleInput(u64 k) {
    bool left = k & HidNpadButton_AnyLeft, right = k & HidNpadButton_AnyRight;
    bool up = k & HidNpadButton_AnyUp, dn = k & HidNpadButton_AnyDown;
    bool a = k & HidNpadButton_A, b = k & HidNpadButton_B;

    if (k & HidNpadButton_Plus) {
        app.running = false;
        return;
    }
    if (app.launchTime > 0) return;

    if (app.menu.open) {
        int n = (int)app.menu.items.size();
        if (up && app.menu.sel > 0) { app.menu.sel--; gAudio.play(SFX_MOVE); }
        if (dn && app.menu.sel < n - 1) { app.menu.sel++; gAudio.play(SFX_MOVE); }
        if (b) { app.menu.open = false; gAudio.play(SFX_BACK); }
        else if (a && n) {
            Action act = app.menu.items[app.menu.sel].action;
            if (act != ACT_PLAY) gAudio.play(act == ACT_CLOSE ? SFX_BACK : SFX_SELECT);
            runAction(act);
        }
        return;
    }
    if (app.viewer) {
        if (a || b) { app.viewer = false; gAudio.play(SFX_BACK); }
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
                if (R_SUCCEEDED(pselShowUserCreator())) {
                    loadProfiles();
                    app.activeProfile = 0;
                    app.profileSel = (int)gProfiles.size();
                }
            } else {
                app.activeProfile = app.profileSel - 1;
                app.screen = SCR_HOME;
                app.focus = FOCUS_GAMES;
                app.tab = 0;
                app.fade = 1.0f;
                app.selTime = 0;
            }
        }
        return;
    }

    // ---- HOME ----
    if (k & HidNpadButton_L) {
        if (app.tab != 0) { app.tab = 0; app.focus = FOCUS_GAMES; gAudio.play(SFX_TAB); }
    }
    if (k & HidNpadButton_R) {
        if (app.tab != 1) { app.tab = 1; app.focus = FOCUS_GAMES; gAudio.play(SFX_TAB); }
    }
    if (b) {
        gAudio.play(SFX_BACK);
        goProfiles();
        return;
    }

    if (app.focus == FOCUS_TOP) {
        if (left && app.topSel > 0) { app.topSel--; gAudio.play(SFX_MOVE); }
        if (right && app.topSel < 2) { app.topSel++; gAudio.play(SFX_MOVE); }
        if (dn) { app.focus = FOCUS_GAMES; gAudio.play(SFX_MOVE); }
        if (a) {
            gAudio.play(SFX_SELECT);
            if (app.topSel == 0) searchGame();
            else if (app.topSel == 1) openSettings();
            else goProfiles();
        }
        return;
    }

    if (app.tab == 1) {
        if (left && app.mediaSel > 0) { app.mediaSel--; gAudio.play(SFX_MOVE); }
        if (right && app.mediaSel < 1) { app.mediaSel++; gAudio.play(SFX_MOVE); }
        if (up) { app.focus = FOCUS_TOP; gAudio.play(SFX_MOVE); }
        if (a) {
            gAudio.play(SFX_SELECT);
            if (app.mediaSel == 0) app.viewer = true;
            else gAudio.setMusic(!gAudio.musicOn);
        }
        return;
    }

    switch (app.focus) {
        case FOCUS_GAMES:
            if (left) selectGame(app.game - 1);
            if (right) selectGame(app.game + 1);
            if (up) { app.focus = FOCUS_TOP; gAudio.play(SFX_MOVE); }
            if (dn && !gGames.empty()) { app.focus = FOCUS_BUTTONS; app.buttonSel = 0; gAudio.play(SFX_MOVE); }
            if (a) launchGame();
            break;
        case FOCUS_BUTTONS:
            if (left && app.buttonSel > 0) { app.buttonSel--; gAudio.play(SFX_MOVE); }
            if (right && app.buttonSel < 1) { app.buttonSel++; gAudio.play(SFX_MOVE); }
            if (up) { app.focus = FOCUS_GAMES; gAudio.play(SFX_MOVE); }
            if (dn) { app.focus = FOCUS_CARDS; app.cardSel = 0; gAudio.play(SFX_MOVE); }
            if (a) {
                if (app.buttonSel == 0) launchGame();
                else {
                    gAudio.play(SFX_SELECT);
                    openMenu(ellipsize(gGames[app.game].name, 30, true, 520), {},
                             {{"Jogar", ACT_PLAY}, {"Baixar wallpaper novamente", ACT_REDOWNLOAD}, {"Fechar", ACT_CLOSE}});
                }
            }
            break;
        case FOCUS_CARDS:
            if (left && app.cardSel > 0) { app.cardSel--; gAudio.play(SFX_MOVE); }
            if (right && app.cardSel < 1) { app.cardSel++; gAudio.play(SFX_MOVE); }
            if (up) { app.focus = FOCUS_BUTTONS; gAudio.play(SFX_MOVE); }
            if (a) {
                gAudio.play(SFX_SELECT);
                const Game& g = gGames[app.game];
                if (app.cardSel == 0)
                    openMenu("Resumo do Jogo",
                             {ellipsize(g.name, 22, false, 540), "Publicadora: " + ellipsize(g.publisher, 22, false, 400),
                              "Versão: " + (g.version.empty() ? std::string("-") : g.version), "Title ID: " + titleHex(g.id)},
                             {{"Fechar", ACT_CLOSE}});
                else app.viewer = true;
            }
            break;
        default: break;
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
    app.tabAnim = approachf(app.tabAnim, (float)app.tab, 14, dt);
    app.cardsAnim = approachf(app.cardsAnim, app.focus == FOCUS_CARDS ? 1.0f : 0.0f, 12, dt);
    app.parallax = approachf(app.parallax, 0, 4, dt);
    app.bgT = std::min(1.0f, app.bgT + dt * 2.2f);

    if (app.launchTime > 0) {
        app.launchTime += dt;
        if (app.launchTime > 8.0f) {
            app.launchTime = 0;
            app.showToast("O sistema não iniciou o jogo");
        }
    }

    gWalls.poll(app.bgCur, app.bgPrev);
    if (!gGames.empty()) {
        const Game& g = gGames[app.game];
        app.selTime += dt;
        // espera a selecao estabilizar antes de buscar
        if (app.screen == SCR_HOME && app.selTime > 0.25f) gWalls.request(g.id);
        SDL_Texture* want = gWalls.get(g.id);
        if (!want) want = g.blur;
        if (want != app.bgCur) {
            app.bgPrev = app.bgCur;
            app.bgCur = want;
            app.bgT = 0;
        }
    }
}

// ============================================================================
//  Renderizacao: perfis
// ============================================================================
static void renderProfiles() {
    drawAtmosphere();
    drawParticles(1.0f);

    drawText("Bem-vindo de volta ao PlayStation", SCREEN_W / 2, 122, 44, WHITE, 1);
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
            iconPlus(x, y, r * 0.3f, WHITE);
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
    drawAtmosphere();
    if (app.tab == 0) {
        drawBgLayer(app.bgPrev, app.bgT < 1 ? 1.0f : 0.0f, app.parallax * 0.3f);
        drawBgLayer(app.bgCur, app.bgT, app.parallax);
    }
    // degrades para contraste dos textos
    gradientQuad(0, 0, 820, SCREEN_H, rgba(4, 6, 14, 220), rgba(4, 6, 14, 0), rgba(4, 6, 14, 0), rgba(4, 6, 14, 220));
    gradientQuad(0, 0, SCREEN_W, 250, rgba(2, 3, 10, 190), rgba(2, 3, 10, 190), rgba(2, 3, 10, 0), rgba(2, 3, 10, 0));
    gradientQuad(0, 340, SCREEN_W, 380, rgba(2, 3, 10, 0), rgba(2, 3, 10, 0), rgba(2, 3, 10, 235), rgba(2, 3, 10, 235));
}

static void renderTopBar() {
    const char* tabs[2] = {"Jogos", "Mídia"};
    float x = 64;
    for (int i = 0; i < 2; i++) {
        bool on = app.tab == i;
        drawText(tabs[i], x, 24, 27, on ? WHITE : rgba(200, 204, 218, 150), 0, on);
        x += textWidth(tabs[i], 27, on) + 40;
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
}

static void renderCarousel() {
    const float anchor = 64, small = 74, big = 104, gap = 12, top = 84;
    int n = (int)gGames.size();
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
            float rad = lerpf(12, 17, f);
            const Game& g = gGames[i];
            if (i == app.game && app.focus == FOCUS_GAMES) glowBorder(r, rad, f);
            else if (i == app.game) strokeRounded({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, rad + 3, 2, rgba(255, 255, 255, 130));
            if (g.icon) fillRounded(r, rad, rgba(255, 255, 255, (int)(255 * alpha)), g.icon, coverUV(g.icon, 1, 1));
            else {
                fillRounded(r, rad, rgba(50, 58, 90, (int)(255 * alpha)));
                drawText(ellipsize(g.name, 13, false, (int)w - 10), x + w / 2, top + w / 2 - 9, 13, withAlpha(WHITE, alpha), 1);
            }
        }
        x += w + gap;
    }

    // etiqueta NSW + nome, ao lado direito do card selecionado
    float nx = anchor + big + 16;
    SDL_FRect tag = {nx, 164, 42, 21};
    fillRounded(tag, 5, rgba(255, 255, 255, 240));
    drawText("NSW", nx + 21, 165, 14, DARK, 1, true, false);
    drawText(ellipsize(gGames[app.game].name, 22, false, 760), nx + 54, 160, 22, WHITE);
}

static void renderCard(SDL_FRect r, bool focused, const std::string& title) {
    if (focused) glowBorder(r, 16, 1.0f);
    fillRounded(r, 16, rgba(30, 36, 58, focused ? 225 : 175));
    strokeRounded(r, 16, 1.2f, rgba(255, 255, 255, 40));
    drawText(title, r.x + 20, r.y + 16, 20, WHITE, 0, true);
}

static void renderGameDetails() {
    const Game& g = gGames[app.game];
    float shift = -78 * app.cardsAnim;
    float in = clampf(app.selTime * 3.5f, 0.15f, 1);

    drawText(ellipsize(g.name, 46, true, 800), 64, 390 + shift, 46, withAlpha(WHITE, in), 0, true);
    std::string sub = g.publisher + "  •  Instalado" + (g.version.empty() ? "" : "  •  v" + g.version);
    drawText(ellipsize(sub, 20, false, 760), 66, 456 + shift, 20, withAlpha(rgba(205, 210, 228, 230), in));

    bool fp = app.focus == FOCUS_BUTTONS && app.buttonSel == 0;
    bool fm = app.focus == FOCUS_BUTTONS && app.buttonSel == 1;
    SDL_FRect play = {64, 504 + shift, 236, 60};
    if (fp) glowBorder(play, 30, 1.0f);
    fillRounded(play, 30, fp ? WHITE : rgba(255, 255, 255, 50));
    drawText("Jogar", play.x + play.w / 2, play.y + 14, 24, fp ? DARK : WHITE, 1, true, !fp);

    SDL_FRect more = {320, 504 + shift, 60, 60};
    if (fm) glowBorder(more, 30, 1.0f);
    fillRounded(more, 30, fm ? WHITE : rgba(255, 255, 255, 50));
    for (int i = -1; i <= 1; i++) fillCircle(more.x + 30 + i * 12, more.y + 30, 3.5f, fm ? DARK : WHITE);

    float cy = 626 - 108 * app.cardsAnim;
    SDL_FRect c1 = {64, cy, 420, 176};
    SDL_FRect c2 = {508, cy, 420, 176};
    renderCard(c1, app.focus == FOCUS_CARDS && app.cardSel == 0, "Resumo do Jogo");
    drawText(ellipsize(g.name, 18, false, 380), c1.x + 20, c1.y + 58, 18, rgba(220, 224, 240, 230));
    drawText(ellipsize(g.publisher, 16, false, 380), c1.x + 20, c1.y + 88, 16, rgba(180, 188, 210, 220));
    drawText("Title ID: " + titleHex(g.id), c1.x + 20, c1.y + 116, 16, rgba(180, 188, 210, 220));

    renderCard(c2, app.focus == FOCUS_CARDS && app.cardSel == 1, "Galeria & Capturas");
    SDL_Texture* art = app.bgCur;
    if (art) {
        SDL_FRect th = {c2.x + 20, c2.y + 52, 184, 104};
        fillRounded(th, 10, WHITE, art, coverUV(art, th.w, th.h));
    }
    drawText("Ver arte do jogo", c2.x + 224, c2.y + 90, 17, rgba(200, 206, 226, 230));
}

static void renderMedia() {
    drawText("Mídia", 64, 130, 40, WHITE, 0, true);
    const char* titles[2] = {"Galeria", "Música ambiente"};
    std::string subs[2] = {"Arte do jogo selecionado", gAudio.musicOn ? "Tocando" : "Pausada"};
    for (int i = 0; i < 2; i++) {
        SDL_FRect r = {64 + i * 344.0f, 210, 320, 210};
        renderCard(r, app.focus != FOCUS_TOP && app.mediaSel == i, titles[i]);
        drawText(subs[i], r.x + 20, r.y + 164, 18, rgba(190, 198, 220, 230));
        if (i == 0 && app.bgCur) {
            SDL_FRect th = {r.x + 20, r.y + 52, 280, 100};
            fillRounded(th, 10, WHITE, app.bgCur, coverUV(app.bgCur, th.w, th.h));
        } else if (i == 1) {
            for (int b = 0; b < 24; b++) {
                float h = gAudio.musicOn ? 14 + 34 * std::fabs(std::sin(gTime * 1.8f + b * 0.55f)) : 6;
                SDL_FRect bar = {r.x + 24 + b * 11.5f, r.y + 104 - h / 2, 6, h};
                fillRounded(bar, 3, rgba(150, 185, 255, 200));
            }
        }
    }
}

static void renderHome() {
    renderBackground();
    drawParticles(0.25f);
    renderTopBar();
    if (app.tab == 1) renderMedia();
    else if (gGames.empty()) {
        drawText("Nenhum jogo instalado encontrado", SCREEN_W / 2, 340, 30, WHITE, 1);
    } else {
        renderCarousel();
        renderGameDetails();
    }
}

// ============================================================================
//  Sobreposicoes
// ============================================================================
static void renderOverlays() {
    if (app.viewer) {
        gradientQuad(0, 0, SCREEN_W, SCREEN_H, rgba(0, 0, 0, 255), rgba(0, 0, 0, 255), rgba(0, 0, 0, 255), rgba(0, 0, 0, 255));
        if (app.bgCur) drawBgLayer(app.bgCur, 1.0f, 0);
        drawText("B  Voltar", SCREEN_W - 40, 670, 20, WHITE, 2);
    }
    if (app.menu.open) {
        SDL_Color dim = rgba(0, 0, 0, 170);
        gradientQuad(0, 0, SCREEN_W, SCREEN_H, dim, dim, dim, dim);
        const Menu& m = app.menu;
        float h = 100 + m.info.size() * 34.0f + m.items.size() * 58.0f + 16;
        SDL_FRect p = {340, (SCREEN_H - h) / 2, 600, h};
        fillRounded(p, 22, rgba(24, 28, 46, 248));
        strokeRounded(p, 22, 1.2f, rgba(255, 255, 255, 50));
        drawText(m.title, SCREEN_W / 2, p.y + 28, 30, WHITE, 1, true);
        float y = p.y + 90;
        for (const auto& s : m.info) {
            drawText(s, p.x + 32, y, 20, rgba(210, 216, 235, 240));
            y += 34;
        }
        for (size_t i = 0; i < m.items.size(); i++) {
            bool sel = (int)i == m.sel;
            SDL_FRect r = {p.x + 24, y + 4, p.w - 48, 50};
            if (sel) glowBorder(r, 25, 0.8f);
            fillRounded(r, 25, sel ? WHITE : rgba(255, 255, 255, 24));
            drawText(m.items[i].label, SCREEN_W / 2, r.y + 11, 21, sel ? DARK : WHITE, 1, false, !sel);
            y += 58;
        }
    }
    if (app.toastTime > 0) {
        float a = clampf(app.toastTime * 2, 0, 1);
        float w = textWidth(app.toast, 20) + 48.0f;
        SDL_FRect r = {SCREEN_W - w - 40, 80, w, 46};
        fillRounded(r, 23, rgba(30, 34, 54, (int)(240 * a)));
        drawText(app.toast, r.x + 24, r.y + 10, 20, withAlpha(WHITE, a));
    }
    if (app.launchTime > 0) {
        SDL_Color c = rgba(0, 0, 0, (int)(clampf(app.launchTime * 2.5f, 0, 1) * 235));
        gradientQuad(0, 0, SCREEN_W, SCREEN_H, c, c, c, c);
        const Game& g = gGames[app.game];
        if (g.icon) fillRounded({540, 230, 200, 200}, 28, WHITE, g.icon, coverUV(g.icon, 1, 1));
        drawText("Iniciando...", SCREEN_W / 2, 468, 26, GOLD, 1);
    }
    if (app.fade > 0) {
        SDL_Color c = rgba(0, 0, 0, (int)(app.fade * app.fade * 255));
        gradientQuad(0, 0, SCREEN_W, SCREEN_H, c, c, c, c);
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
int main(int, char**) {
    romfsInit();
    plInitialize(PlServiceType_User);
    nsInitialize();
    accountInitialize(AccountServiceType_System);
    bool sockets = R_SUCCEEDED(socketInitializeDefault());
    bool curlOk = sockets && curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;

    mkdir("sdmc:/switch", 0777);
    mkdir(BASE_DIR, 0777);
    mkdir(MEDIA_DIR, 0777);
    mkdir(CACHE_DIR, 0777);
    mkdir(BASE_DIR "/sfx", 0777);

    bool ok = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) == 0;
    if (ok) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
        IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
        TTF_Init();
        Mix_Init(MIX_INIT_OGG);
        gWindow = SDL_CreateWindow("PS5Launcher", 0, 0, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
        if (gWindow) gRen = SDL_CreateRenderer(gWindow, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        ok = gRen && R_SUCCEEDED(plGetSharedFontByType(&gFontData, PlSharedFontType_Standard));
    }

    if (ok) {
        SDL_SetRenderDrawBlendMode(gRen, SDL_BLENDMODE_BLEND);
        srand((unsigned)time(nullptr));
        createGlow();
        initParticles();
        loadingScreen(0);
        loadProfiles();
        loadGames(loadingScreen);
        gAudio.init();
        gWalls.init(curlOk);

        Input input;
        input.init();
        Uint64 last = SDL_GetPerformanceCounter();
        const double freq = (double)SDL_GetPerformanceFrequency();

        while (app.running && appletMainLoop()) {
            Uint64 now = SDL_GetPerformanceCounter();
            float dt = clampf((float)((now - last) / freq), 0.0f, 0.05f);
            last = now;
            gFrame++;

            SDL_Event e;
            while (SDL_PollEvent(&e))
                if (e.type == SDL_QUIT) app.running = false;

            input.update(dt);
            handleInput(input.down);
            update(dt);

            SDL_SetRenderDrawColor(gRen, 0, 0, 0, 255);
            SDL_RenderClear(gRen);
            if (app.screen == SCR_PROFILES) renderProfiles();
            else renderHome();
            renderOverlays();
            SDL_RenderPresent(gRen);
        }
    }

    // ---- limpeza ----
    gWalls.shutdown();
    gAudio.shutdown();
    for (auto& g : gGames) {
        if (g.icon) SDL_DestroyTexture(g.icon);
        if (g.blur) SDL_DestroyTexture(g.blur);
    }
    for (auto& p : gProfiles)
        if (p.avatar) SDL_DestroyTexture(p.avatar);
    for (auto& t : gTextCache) SDL_DestroyTexture(t.second.tex);
    for (auto& f : gFonts)
        if (f.second) TTF_CloseFont(f.second);
    if (gGlow) SDL_DestroyTexture(gGlow);
    if (gRen) SDL_DestroyRenderer(gRen);
    if (gWindow) SDL_DestroyWindow(gWindow);
    Mix_Quit();
    TTF_Quit();
    IMG_Quit();
    SDL_Quit();

    if (curlOk) curl_global_cleanup();
    if (sockets) socketExit();
    accountExit();
    nsExit();
    plExit();
    romfsExit();
    return 0;
}
