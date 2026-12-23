#include <switch.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <SDL2/SDL_mixer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

const int SCREEN_W = 1280;
const int SCREEN_H = 720;

enum AppState {
    STATE_INTRO = 0,
    STATE_PROFILE,
    STATE_HOME
};

struct Particle {
    float x;
    float y;
    float vx;
    float vy;
    float size;
    float alpha;
    bool isGold;
};

struct UserProfile {
    AccountUid uid;
    std::string name;
    SDL_Texture* avatar;
    SDL_Color bgColor;
};

struct HomeItem {
    u64 titleId = 0;
    std::string title;
    std::string subtitle;
    SDL_Color themeColor = {18, 32, 68, 255};
    SDL_Color cardColor = {40, 80, 160, 255};
    bool isMedia = false;
    SDL_Texture* coverTex = nullptr;
    SDL_Texture* bgTex = nullptr;
    float animScale = 1.0f;
};

SDL_Window* window = nullptr;
SDL_Renderer* renderer = nullptr;
TTF_Font* fontLarge = nullptr;
TTF_Font* fontMedium = nullptr;
TTF_Font* fontSmall = nullptr;

bool audioReady = false;
Mix_Chunk* sfxMove = nullptr;
Mix_Chunk* sfxSelect = nullptr;
Mix_Chunk* sfxTab = nullptr;
Mix_Music* bgmMusic = nullptr;

AppState currentState = STATE_INTRO;
float stateTimer = 0.0f;
float globalTime = 0.0f;
float globalFadeIn = 1.0f;

std::vector<Particle> particles;
std::vector<UserProfile> profiles;
int selectedProfile = 0;

std::vector<HomeItem> gameItems;
std::vector<HomeItem> mediaItems;
int currentTab = 0;
int selectedItem = 0;

SDL_Color currentBg = {6, 9, 18, 255};
SDL_Color targetBg = {6, 9, 18, 255};

// Animacoes da Home
float carouselScrollX = 0.0f;
float infoAnim = 1.0f;
float bgFade = 1.0f;
SDL_Texture* prevBgTex = nullptr;
SDL_Texture* currBgTex = nullptr;
float bgParallaxX = 0.0f;
float targetParallaxX = 0.0f;

// Mensagem temporaria (toast)
std::string toastMessage;
float toastTimer = 0.0f;

float Clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

float EaseOutCubic(float t) {
    t = Clamp01(t);
    float inv = 1.0f - t;
    return 1.0f - (inv * inv * inv);
}

Uint8 LerpU8(Uint8 a, Uint8 b, float t) {
    t = Clamp01(t);
    return (Uint8)(a + (b - a) * t);
}

float LerpF(float a, float b, float t) {
    t = Clamp01(t);
    return a + (b - a) * t;
}

bool FileExists(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f) {
        std::fclose(f);
        return true;
    }
    return false;
}

void ShowToast(const std::string& msg, float duration = 2.8f) {
    toastMessage = msg;
    toastTimer = duration;
}

void PlaySfx(Mix_Chunk* chunk) {
    if (audioReady && chunk) {
        Mix_PlayChannel(-1, chunk, 0);
    }
}

Mix_Chunk* LoadSfxWithFallback(const char* filename) {
    std::string romPath = std::string("romfs:/sfx/") + filename;
    if (FileExists(romPath)) {
        Mix_Chunk* c = Mix_LoadWAV(romPath.c_str());
        if (c) return c;
    }
    std::string sdPath = std::string("sdmc:/switch/ps5-launcher/sfx/") + filename;
    if (FileExists(sdPath)) {
        return Mix_LoadWAV(sdPath.c_str());
    }
    return nullptr;
}

Mix_Music* LoadMusicWithFallback(const char* filename) {
    std::string romPath = std::string("romfs:/sfx/") + filename;
    if (FileExists(romPath)) {
        Mix_Music* m = Mix_LoadMUS(romPath.c_str());
        if (m) return m;
    }
    std::string sdPath = std::string("sdmc:/switch/ps5-launcher/sfx/") + filename;
    if (FileExists(sdPath)) {
        return Mix_LoadMUS(sdPath.c_str());
    }
    return nullptr;
}

SDL_Texture* LoadTextureFromFile(const std::string& path) {
    SDL_Surface* surf = IMG_Load(path.c_str());
    if (!surf) return nullptr;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
    SDL_FreeSurface(surf);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    return tex;
}

SDL_Texture* LoadTextureFromMemoryJpg(const void* data, size_t size) {
    if (!data || size == 0) return nullptr;
    SDL_RWops* rw = SDL_RWFromConstMem(data, (int)size);
    if (!rw) return nullptr;
    SDL_Surface* surf = IMG_LoadTyped_RW(rw, 1, "JPG");
    if (!surf) return nullptr;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
    SDL_FreeSurface(surf);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    return tex;
}

void DrawText(TTF_Font* font, const std::string& text, int x, int y, SDL_Color color, bool center = false) {
    if (!font || text.empty() || color.a == 0) return;
    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, text.c_str(), color);
    if (!surf) return;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureAlphaMod(tex, color.a);
        SDL_Rect dst = {x, y, surf->w, surf->h};
        if (center) {
            dst.x = x - surf->w / 2;
            dst.y = y - surf->h / 2;
        }
        SDL_RenderCopy(renderer, tex, nullptr, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

void DrawRoundedBox(int x, int y, int w, int h, int r, SDL_Color color) {
    if (w <= 0 || h <= 0 || color.a == 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r < 0) r = 0;

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);

    SDL_Rect center = {x + r, y, w - 2 * r, h};
    SDL_Rect left = {x, y + r, r, h - 2 * r};
    SDL_Rect right = {x + w - r, y + r, r, h - 2 * r};
    SDL_RenderFillRect(renderer, &center);
    SDL_RenderFillRect(renderer, &left);
    SDL_RenderFillRect(renderer, &right);

    for (int i = 0; i < r; i++) {
        for (int j = 0; j < r; j++) {
            if (i * i + j * j <= r * r) {
                SDL_RenderDrawPoint(renderer, x + r - i - 1, y + r - j - 1);
                SDL_RenderDrawPoint(renderer, x + w - r + i, y + r - j - 1);
                SDL_RenderDrawPoint(renderer, x + r - i - 1, y + h - r + j);
                SDL_RenderDrawPoint(renderer, x + w - r + i, y + h - r + j);
            }
        }
    }
}

void InitParticles() {
    particles.clear();
    for (int i = 0; i < 75; i++) {
        Particle p;
        p.x = (float)(std::rand() % SCREEN_W);
        p.y = (float)(std::rand() % SCREEN_H);
        p.vx = ((std::rand() % 100) - 50) * 0.014f;
        p.vy = -0.18f - (std::rand() % 100) * 0.007f;
        p.size = 2.0f + (std::rand() % 4);
        p.alpha = 70.0f + (std::rand() % 165);
        p.isGold = (i % 3 != 0);
        particles.push_back(p);
    }
}

void UpdateAndDrawParticles(float dt, float parallaxDelta) {
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    for (auto& p : particles) {
        p.x += p.vx * dt * 60.0f + parallaxDelta * (p.size * 0.12f);
        p.y += p.vy * dt * 60.0f;
        if (p.y < -10) {
            p.y = SCREEN_H + 10.0f;
            p.x = (float)(std::rand() % SCREEN_W);
        }
        if (p.x < -10) p.x = SCREEN_W + 10.0f;
        if (p.x > SCREEN_W + 10) p.x = -10.0f;

        float twinkle = 0.75f + 0.25f * std::sin(globalTime * 2.2f + p.x * 0.02f);
        Uint8 a = (Uint8)(p.alpha * twinkle);
        if (p.isGold) {
            SDL_SetRenderDrawColor(renderer, 255, 205, 100, a);
        } else {
            SDL_SetRenderDrawColor(renderer, 100, 180, 255, a);
        }
        SDL_Rect rect = {(int)p.x, (int)p.y, (int)p.size, (int)p.size};
        SDL_RenderFillRect(renderer, &rect);
    }
}

void DrawAtmosphericWaves(SDL_Color baseColor, float parallaxX) {
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

    // Gradiente vertical suave estilo PS5
    const int stripH = 6;
    for (int y = 0; y < SCREEN_H; y += stripH) {
        float t = (float)y / (float)SCREEN_H;
        Uint8 r = (Uint8)(baseColor.r * (0.45f + 0.55f * (1.0f - std::fabs(t - 0.45f))));
        Uint8 g = (Uint8)(baseColor.g * (0.45f + 0.55f * (1.0f - std::fabs(t - 0.45f))));
        Uint8 b = (Uint8)(baseColor.b * (0.55f + 0.45f * (1.0f - std::fabs(t - 0.45f))));
        SDL_SetRenderDrawColor(renderer, r, g, b, 255);
        SDL_Rect row = {0, y, SCREEN_W, stripH};
        SDL_RenderFillRect(renderer, &row);
    }

    // Ondas luminosas suaves em camadas
    const int stepX = 16;
    for (int layer = 0; layer < 3; layer++) {
        float baseY = 390.0f + layer * 85.0f;
        float freq = 0.0038f + layer * 0.0012f;
        float speed = 0.65f + layer * 0.35f;
        float amp = 38.0f + layer * 14.0f;
        float phase = globalTime * speed + parallaxX * (0.015f + layer * 0.008f) + layer * 1.7f;

        for (int x = 0; x < SCREEN_W; x += stepX) {
            float waveY = baseY + std::sin(x * freq + phase) * amp
                                + std::cos(x * freq * 0.5f - phase * 0.6f) * (amp * 0.45f);
            if (layer == 0) {
                SDL_SetRenderDrawColor(renderer, 60, 140, 255, 22);
            } else if (layer == 1) {
                SDL_SetRenderDrawColor(renderer, 255, 195, 95, 16);
            } else {
                SDL_SetRenderDrawColor(renderer, 90, 175, 255, 18);
            }
            SDL_Rect ribbon = {x, (int)waveY, stepX + 1, SCREEN_H - (int)waveY};
            SDL_RenderFillRect(renderer, &ribbon);

            // Borda brilhante fina no topo da onda
            SDL_SetRenderDrawColor(renderer,
                                   (layer == 1) ? 255 : 130,
                                   (layer == 1) ? 215 : 195,
                                   (layer == 1) ? 130 : 255,
                                   38);
            SDL_Rect crest = {x, (int)waveY, stepX + 1, 2};
            SDL_RenderFillRect(renderer, &crest);
        }
    }
}

void DrawBackgroundTextureWithParallax(SDL_Texture* tex, Uint8 alpha, float parallaxX) {
    if (!tex || alpha == 0) return;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureAlphaMod(tex, alpha);

    // Leve zoom (overscan) para permitir deslocamento parallax sem bordas pretas
    const int marginX = 48;
    const int marginY = 24;
    int offsetX = (int)std::max((float)-marginX, std::min((float)marginX, parallaxX));
    SDL_Rect dst = {
        -marginX + offsetX,
        -marginY,
        SCREEN_W + marginX * 2,
        SCREEN_H + marginY * 2
    };
    SDL_RenderCopy(renderer, tex, nullptr, &dst);
}

void DrawHomeBackground(float dt, float parallaxDelta) {
    // Atualiza crossfade (300ms)
    if (bgFade < 1.0f) {
        bgFade = std::min(1.0f, bgFade + dt / 0.30f);
        if (bgFade >= 1.0f) {
            prevBgTex = nullptr;
        }
    }

    // Sempre desenha fundo atmosferico + ondas por baixo para transicao limpa
    DrawAtmosphericWaves(currentBg, bgParallaxX);

    if (prevBgTex && bgFade < 1.0f) {
        Uint8 prevAlpha = (Uint8)((1.0f - EaseOutCubic(bgFade)) * 255.0f);
        DrawBackgroundTextureWithParallax(prevBgTex, prevAlpha, bgParallaxX);
    }
    if (currBgTex) {
        Uint8 currAlpha = (Uint8)(EaseOutCubic(bgFade) * 255.0f);
        DrawBackgroundTextureWithParallax(currBgTex, currAlpha, bgParallaxX);
    }

    // Vinheta escura suave sobre wallpapers personalizados para garantir leitura
    if ((currBgTex && bgFade > 0.0f) || (prevBgTex && bgFade < 1.0f)) {
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer, 6, 10, 20, 115);
        SDL_Rect overlayTop = {0, 0, SCREEN_W, 130};
        SDL_RenderFillRect(renderer, &overlayTop);

        SDL_SetRenderDrawColor(renderer, 6, 10, 20, 145);
        SDL_Rect overlayBottom = {0, 390, SCREEN_W, SCREEN_H - 390};
        SDL_RenderFillRect(renderer, &overlayBottom);
    }

    UpdateAndDrawParticles(dt, parallaxDelta);
}

void LoadSwitchProfiles() {
    profiles.clear();
    if (R_SUCCEEDED(accountInitialize(AccountServiceType_System))) {
        AccountUid uids[ACC_USER_LIST_SIZE];
        s32 count = 0;
        if (R_SUCCEEDED(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &count)) && count > 0) {
            for (s32 i = 0; i < count; i++) {
                AccountProfile prof;
                if (R_SUCCEEDED(accountGetProfile(&prof, uids[i]))) {
                    AccountProfileBase base;
                    if (R_SUCCEEDED(accountProfileGet(&prof, nullptr, &base))) {
                        UserProfile up;
                        up.uid = uids[i];
                        up.name = std::string(base.nickname);
                        up.avatar = nullptr;
                        up.bgColor = (i % 2 == 0) ? SDL_Color{30, 90, 210, 255} : SDL_Color{150, 50, 190, 255};
                        profiles.push_back(up);
                    }
                    accountProfileClose(&prof);
                }
            }
        }
        accountExit();
    }
    if (profiles.empty()) {
        profiles.push_back({{}, "Jogador 1", nullptr, {30, 100, 220, 255}});
        profiles.push_back({{}, "Convidado", nullptr, {50, 160, 110, 255}});
    }
}

void LoadInstalledGames(bool nsReady) {
    gameItems.clear();

    if (nsReady) {
        const s32 chunkSize = 64;
        std::vector<NsApplicationRecord> records(chunkSize);
        s32 offset = 0;
        s32 outCount = 0;
        auto ctrlData = std::make_unique<NsApplicationControlData>();

        while (true) {
            Result rc = nsListApplicationRecord(records.data(), chunkSize, offset, &outCount);
            if (R_FAILED(rc) || outCount <= 0) break;

            for (s32 i = 0; i < outCount; i++) {
                u64 tid = records[i].application_id;
                if (tid == 0) continue;

                std::memset(ctrlData.get(), 0, sizeof(NsApplicationControlData));
                u64 actualSize = 0;
                Result ctrlRc = nsGetApplicationControlData(
                    NsApplicationControlSource_Storage,
                    tid,
                    ctrlData.get(),
                    sizeof(NsApplicationControlData),
                    &actualSize
                );
                if (R_FAILED(ctrlRc)) continue;

                NacpLanguageEntry* langEntry = nullptr;
                if (R_FAILED(nsGetApplicationDesiredLanguage(&ctrlData->nacp, &langEntry)) || !langEntry) {
                    nacpGetLanguageEntry(&ctrlData->nacp, &langEntry);
                }

                std::string gameTitle;
                std::string gameAuthor;
                if (langEntry && langEntry->name[0] != '\0') {
                    gameTitle = std::string(langEntry->name);
                    gameAuthor = (langEntry->author[0] != '\0')
                                     ? std::string(langEntry->author)
                                     : "Pronto para jogar";
                }

                if (gameTitle.empty()) {
                    char tidBuf[32];
                    std::snprintf(tidBuf, sizeof(tidBuf), "Titulo %016llX", (unsigned long long)tid);
                    gameTitle = tidBuf;
                    gameAuthor = "Aplicativo instalado";
                }

                HomeItem item;
                item.titleId = tid;
                item.title = gameTitle;
                item.subtitle = gameAuthor;
                item.isMedia = false;

                u32 hash = (u32)(tid ^ (tid >> 32));
                item.themeColor = {
                    (Uint8)(12 + (hash % 36)),
                    (Uint8)(22 + ((hash >> 8) % 44)),
                    (Uint8)(52 + ((hash >> 16) % 62)),
                    255
                };
                item.cardColor = {
                    (Uint8)(40 + (hash % 85)),
                    (Uint8)(70 + ((hash >> 8) % 95)),
                    (Uint8)(130 + ((hash >> 16) % 110)),
                    255
                };

                char hexId[32];
                std::snprintf(hexId, sizeof(hexId), "%016llX", (unsigned long long)tid);
                std::string mediaBase = std::string("sdmc:/switch/ps5-launcher/media/") + hexId + "/";

                // Capa personalizada ou icone oficial do console
                std::string coverPath = mediaBase + "cover.png";
                if (FileExists(coverPath)) {
                    item.coverTex = LoadTextureFromFile(coverPath);
                }
                if (!item.coverTex && actualSize > sizeof(NacpStruct)) {
                    size_t iconSize = (size_t)(actualSize - sizeof(NacpStruct));
                    if (iconSize > sizeof(ctrlData->icon)) {
                        iconSize = sizeof(ctrlData->icon);
                    }
                    item.coverTex = LoadTextureFromMemoryJpg(ctrlData->icon, iconSize);
                }

                // Wallpaper personalizado
                std::string bgPath = mediaBase + "bg.png";
                if (FileExists(bgPath)) {
                    item.bgTex = LoadTextureFromFile(bgPath);
                }

                gameItems.push_back(item);
            }

            offset += outCount;
            if (outCount < chunkSize || gameItems.size() >= 512) break;
        }
    }

    // Fallback caso nenhum jogo real seja encontrado (ex: emulador)
    if (gameItems.empty()) {
        gameItems = {
            {0, "Biblioteca", "Todos os jogos instalados (Modo Demo)", {18, 32, 68, 255}, {40, 80, 160, 255}, false, nullptr, nullptr, 1.0f},
            {0, "Astro's Playroom", "Pronto para jogar", {20, 55, 110, 255}, {0, 140, 255, 255}, false, nullptr, nullptr, 1.0f},
            {0, "Spider-Man 2", "Continuar aventura", {95, 20, 30, 255}, {210, 40, 55, 255}, false, nullptr, nullptr, 1.0f},
            {0, "God of War", "Ragnarok Edition", {25, 45, 75, 255}, {70, 130, 190, 255}, false, nullptr, nullptr, 1.0f},
            {0, "Homebrew Menu", "Aplicativos e ferramentas", {30, 35, 55, 255}, {90, 100, 140, 255}, false, nullptr, nullptr, 1.0f}
        };
    }

    mediaItems = {
        {0, "YouTube", "Assista videos e lives", {90, 15, 20, 255}, {220, 30, 40, 255}, true, nullptr, nullptr, 1.0f},
        {0, "Galeria de Capturas", "Screenshots e clipes", {20, 50, 85, 255}, {45, 130, 210, 255}, true, nullptr, nullptr, 1.0f},
        {0, "Spotify", "Musica em segundo plano", {15, 70, 35, 255}, {30, 200, 95, 255}, true, nullptr, nullptr, 1.0f}
    };
}

void TriggerSelectionTransition(const std::vector<HomeItem>& activeList, int prevIndex, int newIndex) {
    if (activeList.empty()) return;
    infoAnim = 0.0f;

    SDL_Texture* nextTex = activeList[newIndex].bgTex;
    if (nextTex != currBgTex) {
        prevBgTex = currBgTex;
        currBgTex = nextTex;
        bgFade = 0.0f;
    }

    // Deslocamento parallax suave baseado na direcao/indice
    int delta = newIndex - prevIndex;
    if (delta == 0) {
        targetParallaxX = 0.0f;
    } else {
        targetParallaxX = std::max(-38.0f, std::min(38.0f, bgParallaxX - delta * 14.0f));
    }
}

void FreeHomeTextures(std::vector<HomeItem>& items) {
    for (auto& it : items) {
        if (it.coverTex) {
            SDL_DestroyTexture(it.coverTex);
            it.coverTex = nullptr;
        }
        if (it.bgTex) {
            SDL_DestroyTexture(it.bgTex);
            it.bgTex = nullptr;
        }
    }
}

int main(int argc, char* argv[]) {
    std::srand((unsigned int)std::time(nullptr));

    romfsInit();
    bool nsReady = R_SUCCEEDED(nsInitialize());
    plInitialize(PlServiceType_User);
    psmInitialize();

    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER);
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    TTF_Init();

    if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 2048) == 0) {
        Mix_Init(MIX_INIT_OGG);
        audioReady = true;
        sfxMove = LoadSfxWithFallback("move.wav");
        sfxSelect = LoadSfxWithFallback("select.wav");
        sfxTab = LoadSfxWithFallback("tab.wav");
        bgmMusic = LoadMusicWithFallback("bgm.ogg");
        if (bgmMusic) {
            Mix_VolumeMusic(32);
            Mix_FadeInMusic(bgmMusic, -1, 1600);
        }
    }

    window = SDL_CreateWindow("PS5Launcher", 0, 0, SCREEN_W, SCREEN_H, 0);
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);

    PlFontData fontData;
    if (R_SUCCEEDED(plGetSharedFontByType(&fontData, PlSharedFontType_Standard))) {
        SDL_RWops* rw1 = SDL_RWFromConstMem(fontData.address, fontData.size);
        SDL_RWops* rw2 = SDL_RWFromConstMem(fontData.address, fontData.size);
        SDL_RWops* rw3 = SDL_RWFromConstMem(fontData.address, fontData.size);
        fontLarge = TTF_OpenFontRW(rw1, 1, 42);
        fontMedium = TTF_OpenFontRW(rw2, 1, 24);
        fontSmall = TTF_OpenFontRW(rw3, 1, 18);
    }

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    InitParticles();
    LoadSwitchProfiles();
    LoadInstalledGames(nsReady);

    if (!gameItems.empty()) {
        gameItems[0].animScale = 1.25f;
        currBgTex = gameItems[0].bgTex;
    }

    Uint64 lastTick = SDL_GetPerformanceCounter();
    bool running = true;

    while (running && appletMainLoop()) {
        Uint64 now = SDL_GetPerformanceCounter();
        float dt = (float)(now - lastTick) / (float)SDL_GetPerformanceFrequency();
        lastTick = now;
        if (dt > 0.05f) dt = 0.05f;

        stateTimer += dt;
        globalTime += dt;
        if (globalFadeIn > 0.0f) {
            globalFadeIn = std::max(0.0f, globalFadeIn - dt / 0.85f);
        }
        if (toastTimer > 0.0f) {
            toastTimer = std::max(0.0f, toastTimer - dt);
        }

        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        if (kDown & HidNpadButton_Plus) {
            running = false;
        }

        if (currentState == STATE_INTRO) {
            targetBg = {6, 9, 18, 255};
            if (stateTimer > 2.8f || (kDown & HidNpadButton_A)) {
                if (kDown & HidNpadButton_A) PlaySfx(sfxSelect);
                currentState = STATE_PROFILE;
                stateTimer = 0.0f;
            }
        } else if (currentState == STATE_PROFILE) {
            targetBg = {12, 18, 38, 255};
            if (kDown & HidNpadButton_AnyLeft) {
                selectedProfile = (selectedProfile - 1 + (int)profiles.size()) % (int)profiles.size();
                PlaySfx(sfxMove);
            }
            if (kDown & HidNpadButton_AnyRight) {
                selectedProfile = (selectedProfile + 1) % (int)profiles.size();
                PlaySfx(sfxMove);
            }
            if (kDown & HidNpadButton_A) {
                PlaySfx(sfxSelect);
                currentState = STATE_HOME;
                stateTimer = 0.0f;
                auto& activeList = (currentTab == 0) ? gameItems : mediaItems;
                if (!activeList.empty()) {
                    currBgTex = activeList[selectedItem].bgTex;
                    prevBgTex = nullptr;
                    bgFade = 1.0f;
                    infoAnim = 0.0f;
                }
            }
        } else if (currentState == STATE_HOME) {
            auto& activeList = (currentTab == 0) ? gameItems : mediaItems;

            if ((kDown & HidNpadButton_L) || (kDown & HidNpadButton_R)) {
                currentTab = 1 - currentTab;
                selectedItem = 0;
                carouselScrollX = 0.0f;
                PlaySfx(sfxTab);
                auto& nextList = (currentTab == 0) ? gameItems : mediaItems;
                TriggerSelectionTransition(nextList, 0, 0);
            }

            auto& currentList = (currentTab == 0) ? gameItems : mediaItems;
            if (!currentList.empty()) {
                if (kDown & HidNpadButton_AnyLeft) {
                    int prevIdx = selectedItem;
                    selectedItem = (selectedItem - 1 + (int)currentList.size()) % (int)currentList.size();
                    PlaySfx(sfxMove);
                    TriggerSelectionTransition(currentList, prevIdx, selectedItem);
                }
                if (kDown & HidNpadButton_AnyRight) {
                    int prevIdx = selectedItem;
                    selectedItem = (selectedItem + 1) % (int)currentList.size();
                    PlaySfx(sfxMove);
                    TriggerSelectionTransition(currentList, prevIdx, selectedItem);
                }
                if (kDown & HidNpadButton_A) {
                    PlaySfx(sfxSelect);
                    const HomeItem& chosen = currentList[selectedItem];
                    if (chosen.titleId != 0) {
                        Result rc = appletRequestLaunchApplication(chosen.titleId, nullptr);
                        if (R_FAILED(rc)) {
                            char errBuf[64];
                            std::snprintf(errBuf, sizeof(errBuf), "Nao foi possivel iniciar (0x%X)", rc);
                            ShowToast(errBuf);
                        }
                    } else if (chosen.isMedia) {
                        ShowToast("Recurso de midia ilustrativo");
                    } else {
                        ShowToast("Modo demonstracao: nenhum jogo real encontrado");
                    }
                }

                targetBg = currentList[selectedItem].themeColor;
            }
        }

        // Interpolacao suave da cor de fundo e parallax
        currentBg.r = LerpU8(currentBg.r, targetBg.r, dt * 5.0f);
        currentBg.g = LerpU8(currentBg.g, targetBg.g, dt * 5.0f);
        currentBg.b = LerpU8(currentBg.b, targetBg.b, dt * 5.0f);

        float prevParallax = bgParallaxX;
        targetParallaxX = LerpF(targetParallaxX, 0.0f, dt * 1.8f);
        bgParallaxX = LerpF(bgParallaxX, targetParallaxX, dt * 7.5f);
        float parallaxDelta = bgParallaxX - prevParallax;

        SDL_SetRenderDrawColor(renderer, currentBg.r, currentBg.g, currentBg.b, 255);
        SDL_RenderClear(renderer);

        if (currentState == STATE_HOME) {
            DrawHomeBackground(dt, parallaxDelta);
        } else {
            DrawAtmosphericWaves(currentBg, 0.0f);
            UpdateAndDrawParticles(dt, 0.0f);
        }

        if (currentState == STATE_INTRO) {
            Uint8 alpha = (Uint8)std::min(255.0f, (stateTimer / 1.2f) * 255.0f);
            DrawText(fontLarge, "PLAYSTATION  NX", SCREEN_W / 2, SCREEN_H / 2 - 20, {255, 255, 255, alpha}, true);
            DrawText(fontSmall, "Pressione (A) para pular", SCREEN_W / 2, SCREEN_H - 60, {160, 180, 210, alpha}, true);
        } else if (currentState == STATE_PROFILE) {
            DrawText(fontLarge, "Quem esta usando este console?", SCREEN_W / 2, 130, {255, 255, 255, 255}, true);
            DrawText(fontSmall, "Selecione um perfil para iniciar", SCREEN_W / 2, 180, {170, 190, 220, 255}, true);

            int totalW = (int)profiles.size() * 220;
            int startX = (SCREEN_W - totalW) / 2 + 30;
            for (size_t i = 0; i < profiles.size(); i++) {
                bool sel = ((int)i == selectedProfile);
                int x = startX + (int)i * 220;
                int y = sel ? 265 : 290;
                int size = sel ? 160 : 130;

                if (sel) {
                    float pulse = 0.5f + 0.5f * std::sin(globalTime * 4.5f);
                    Uint8 glowA = (Uint8)(90 + pulse * 100);
                    DrawRoundedBox(x - 10, y - 10, size + 20, size + 20, 28, {255, 255, 255, glowA});
                    DrawRoundedBox(x - 5, y - 5, size + 10, size + 10, 24, {255, 255, 255, 255});
                }
                DrawRoundedBox(x, y, size, size, 20, profiles[i].bgColor);
                std::string initial = profiles[i].name.empty() ? "P" : profiles[i].name.substr(0, 1);
                DrawText(fontLarge, initial, x + size / 2, y + size / 2, {255, 255, 255, 255}, true);
                DrawText(fontMedium, profiles[i].name, x + size / 2, y + size + 32,
                         sel ? SDL_Color{255, 255, 255, 255} : SDL_Color{150, 160, 180, 255}, true);
            }
        } else if (currentState == STATE_HOME) {
            // Cabecalho: Abas Jogos / Midia
            DrawText(fontMedium, "Jogos", 70, 38, (currentTab == 0) ? SDL_Color{255, 255, 255, 255} : SDL_Color{150, 160, 185, 255});
            DrawText(fontMedium, "Midia", 175, 38, (currentTab == 1) ? SDL_Color{255, 255, 255, 255} : SDL_Color{150, 160, 185, 255});
            DrawRoundedBox((currentTab == 0) ? 70 : 175, 74, (currentTab == 0) ? 68 : 66, 3, 1, {255, 255, 255, 230});

            // Status do sistema: Perfil, Bateria e Relogio
            u32 charge = 100;
            psmGetBatteryChargePercentage(&charge);
            time_t rawtime;
            std::time(&rawtime);
            struct tm* timeinfo = std::localtime(&rawtime);
            char timeBuf[16] = "00:00";
            if (timeinfo) {
                std::strftime(timeBuf, sizeof(timeBuf), "%H:%M", timeinfo);
            }

            DrawRoundedBox(900, 34, 36, 36, 18, profiles[selectedProfile].bgColor);
            std::string pInit = profiles[selectedProfile].name.empty() ? "P" : profiles[selectedProfile].name.substr(0, 1);
            DrawText(fontSmall, pInit, 918, 52, {255, 255, 255, 255}, true);
            DrawText(fontSmall, profiles[selectedProfile].name, 948, 42, {235, 240, 250, 255});

            char statusBuf[32];
            std::snprintf(statusBuf, sizeof(statusBuf), "%u%%   %s", charge, timeBuf);
            DrawText(fontMedium, statusBuf, 1105, 38, {255, 255, 255, 255});

            auto& activeList = (currentTab == 0) ? gameItems : mediaItems;
            if (!activeList.empty()) {
                // Atualiza escala individual de cada card (1.0x -> 1.25x)
                const float baseCardSize = 132.0f;
                const float cardGap = 24.0f;

                for (size_t i = 0; i < activeList.size(); i++) {
                    float targetScale = ((int)i == selectedItem) ? 1.25f : 1.0f;
                    activeList[i].animScale = LerpF(activeList[i].animScale, targetScale, dt * 12.0f);
                }

                // Calcula deslocamento alvo do carrossel para manter o item selecionado bem enquadrado
                float rawSelectedX = 70.0f;
                for (int i = 0; i < selectedItem; i++) {
                    rawSelectedX += baseCardSize * activeList[i].animScale + cardGap;
                }
                float targetScrollX = std::max(0.0f, rawSelectedX - 180.0f);
                carouselScrollX = LerpF(carouselScrollX, targetScrollX, dt * 11.0f);

                // Desenha o carrossel de jogos/midia
                float curX = 70.0f - carouselScrollX;
                for (size_t i = 0; i < activeList.size(); i++) {
                    bool sel = ((int)i == selectedItem);
                    int cardSize = (int)std::round(baseCardSize * activeList[i].animScale);
                    int cardY = 128;

                    if (curX + cardSize >= -40 && curX <= SCREEN_W + 40) {
                        int drawX = (int)std::round(curX);

                        if (sel) {
                            // Borda branca brilhante pulsante estilo PS5
                            float pulse = 0.5f + 0.5f * std::sin(globalTime * 4.8f);
                            Uint8 outerAlpha = (Uint8)(45 + pulse * 65);
                            Uint8 midAlpha = (Uint8)(110 + pulse * 95);

                            DrawRoundedBox(drawX - 11, cardY - 11, cardSize + 22, cardSize + 22, 28, {255, 255, 255, outerAlpha});
                            DrawRoundedBox(drawX - 7, cardY - 7, cardSize + 14, cardSize + 14, 24, {220, 235, 255, midAlpha});
                            DrawRoundedBox(drawX - 4, cardY - 4, cardSize + 8, cardSize + 8, 22, {255, 255, 255, 255});
                        }

                        DrawRoundedBox(drawX, cardY, cardSize, cardSize, 18, activeList[i].cardColor);

                        if (activeList[i].coverTex) {
                            SDL_Rect coverDst = {drawX + 3, cardY + 3, cardSize - 6, cardSize - 6};
                            SDL_RenderCopy(renderer, activeList[i].coverTex, nullptr, &coverDst);
                        } else {
                            std::string abbr = activeList[i].title.empty() ? "?" : activeList[i].title.substr(0, 1);
                            DrawText(fontLarge, abbr, drawX + cardSize / 2, cardY + cardSize / 2, {255, 255, 255, 220}, true);
                        }
                    }

                    curX += (float)cardSize + cardGap;
                }

                // Animacao de fade-in e leve deslize vertical para Titulo, Subtitulo e Botao Jogar
                if (infoAnim < 1.0f) {
                    infoAnim = std::min(1.0f, infoAnim + dt / 0.28f);
                }
                float easedInfo = EaseOutCubic(infoAnim);
                int slideY = (int)((1.0f - easedInfo) * 24.0f);
                Uint8 infoAlpha = (Uint8)(easedInfo * 255.0f);

                DrawText(fontLarge, activeList[selectedItem].title, 70, 425 + slideY, {255, 255, 255, infoAlpha});
                DrawText(fontMedium, activeList[selectedItem].subtitle, 70, 486 + slideY, {205, 220, 240, infoAlpha});

                // Botao branco arredondado "Jogar" com icone do botao A
                int btnX = 70;
                int btnY = 548 + slideY;
                int btnW = 200;
                int btnH = 54;
                DrawRoundedBox(btnX, btnY, btnW, btnH, 27, {255, 255, 255, infoAlpha});

                // Icone circular do botao (A)
                DrawRoundedBox(btnX + 18, btnY + 11, 32, 32, 16, {20, 26, 42, infoAlpha});
                DrawText(fontSmall, "A", btnX + 34, btnY + 27, {255, 255, 255, infoAlpha}, true);

                DrawText(fontMedium, "Jogar", btnX + 122, btnY + 27, {15, 20, 35, infoAlpha}, true);
            }

            DrawText(fontSmall, "[L/R] Trocar Aba   [D-Pad] Navegar   [A] Jogar   [+] Sair para hbmenu",
                     70, 668, {180, 195, 220, 230});
        }

        // Notificacao toast temporaria (se houver)
        if (toastTimer > 0.0f && !toastMessage.empty()) {
            Uint8 toastAlpha = (Uint8)(std::min(1.0f, toastTimer * 2.0f) * 235.0f);
            DrawRoundedBox(SCREEN_W / 2 - 260, 26, 520, 42, 21, {18, 26, 48, toastAlpha});
            DrawText(fontSmall, toastMessage, SCREEN_W / 2, 47, {255, 255, 255, toastAlpha}, true);
        }

        // Animacao de fade-in geral ao abrir o launcher
        if (globalFadeIn > 0.0f) {
            Uint8 blackAlpha = (Uint8)(globalFadeIn * 255.0f);
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, blackAlpha);
            SDL_Rect full = {0, 0, SCREEN_W, SCREEN_H};
            SDL_RenderFillRect(renderer, &full);
        }

        SDL_RenderPresent(renderer);
    }

    FreeHomeTextures(gameItems);
    FreeHomeTextures(mediaItems);

    if (sfxMove) Mix_FreeChunk(sfxMove);
    if (sfxSelect) Mix_FreeChunk(sfxSelect);
    if (sfxTab) Mix_FreeChunk(sfxTab);
    if (bgmMusic) Mix_FreeMusic(bgmMusic);
    if (audioReady) {
        Mix_CloseAudio();
        Mix_Quit();
    }

    if (fontLarge) TTF_CloseFont(fontLarge);
    if (fontMedium) TTF_CloseFont(fontMedium);
    if (fontSmall) TTF_CloseFont(fontSmall);
    TTF_Quit();
    IMG_Quit();

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();

    psmExit();
    plExit();
    if (nsReady) nsExit();
    romfsExit();
    return 0;
}
