#include "states.h"
#include <cmath>
#include <ctime>
#include <cstdio>
#include <algorithm>

const int SCREEN_W = 1280;
const int SCREEN_H = 720;

SDL_Window* window = nullptr;
SDL_Renderer* renderer = nullptr;
TTF_Font* fontLarge = nullptr;
TTF_Font* fontMedium = nullptr;
TTF_Font* fontSmall = nullptr;

AppState currentState = STATE_INTRO;
float stateTimer = 0.0f;

std::vector<Particle> particles;
std::vector<UserProfile> profiles;
int selectedProfile = 0;

std::vector<HomeItem> gameItems;
std::vector<HomeItem> mediaItems;
int currentTab = 0;
int selectedItem = 0;

SDL_Color currentBg = {10, 14, 28, 255};
SDL_Color targetBg = {10, 14, 28, 255};

void DrawText(TTF_Font* font, const std::string& text, int x, int y, SDL_Color color, bool center = false) {
    if (!font || text.empty()) return;
    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, text.c_str(), color);
    if (!surf) return;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
    SDL_Rect dst = {x, y, surf->w, surf->h};
    if (center) {
        dst.x = x - surf->w / 2;
        dst.y = y - surf->h / 2;
    }
    SDL_RenderCopy(renderer, tex, nullptr, &dst);
    SDL_DestroyTexture(tex);
    SDL_FreeSurface(surf);
}

void DrawRoundedBox(int x, int y, int w, int h, int r, SDL_Color color) {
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
                SDL_RenderDrawPoint(renderer, x + r - i, y + r - j);
                SDL_RenderDrawPoint(renderer, x + w - r + i - 1, y + r - j);
                SDL_RenderDrawPoint(renderer, x + r - i, y + h - r + j - 1);
                SDL_RenderDrawPoint(renderer, x + w - r + i - 1, y + h - r + j - 1);
            }
        }
    }
}

void InitParticles() {
    particles.clear();
    for (int i = 0; i < 65; i++) {
        Particle p;
        p.x = rand() % SCREEN_W;
        p.y = rand() % SCREEN_H;
        p.vx = ((rand() % 100) - 50) * 0.015f;
        p.vy = -0.2f - (rand() % 100) * 0.008f;
        p.size = 2.0f + (rand() % 4);
        p.alpha = 80.0f + (rand() % 160);
        p.isGold = (i % 3 != 0);
        particles.push_back(p);
    }
}

void UpdateAndDrawParticles(float dt) {
    for (auto& p : particles) {
        p.x += p.vx * dt * 60.0f;
        p.y += p.vy * dt * 60.0f;
        if (p.y < -10) { p.y = SCREEN_H + 10; p.x = rand() % SCREEN_W; }
        if (p.x < -10) p.x = SCREEN_W + 10;
        if (p.x > SCREEN_W + 10) p.x = -10;
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        if (p.isGold)
            SDL_SetRenderDrawColor(renderer, 255, 200, 90, (Uint8)p.alpha);
        else
            SDL_SetRenderDrawColor(renderer, 90, 170, 255, (Uint8)p.alpha);
        SDL_Rect rect = {(int)p.x, (int)p.y, (int)p.size, (int)p.size};
        SDL_RenderFillRect(renderer, &rect);
    }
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

void InitHomeItems() {
    gameItems = {
        {"Biblioteca", "Todos os jogos instalados", {18, 32, 68, 255}, {40, 80, 160, 255}, false},
        {"Astro's Playroom", "Pronto para jogar", {20, 55, 110, 255}, {0, 140, 255, 255}, false},
        {"Spider-Man 2", "Continuar aventura", {95, 20, 30, 255}, {210, 40, 55, 255}, false},
        {"God of War", "Ragnarok Edition", {25, 45, 75, 255}, {70, 130, 190, 255}, false},
        {"Homebrew Menu", "Aplicativos e ferramentas", {30, 35, 55, 255}, {90, 100, 140, 255}, false}
    };
    mediaItems = {
        {"YouTube", "Assista videos e lives", {90, 15, 20, 255}, {220, 30, 40, 255}, true},
        {"Galeria de Capturas", "Screenshots e clipes", {20, 50, 85, 255}, {45, 130, 210, 255}, true},
        {"Spotify", "Musica em segundo plano", {15, 70, 35, 255}, {30, 200, 95, 255}, true}
    };
}

Uint8 LerpU8(Uint8 a, Uint8 b, float t) {
    return (Uint8)(a + (b - a) * t);
}

int main(int argc, char* argv[]) {
    romfsInit();
    plInitialize(PlServiceType_User);
    psmInitialize();
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER);
    TTF_Init();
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
    InitHomeItems();
    Uint64 lastTick = SDL_GetPerformanceCounter();
    bool running = true;
    while (running && appletMainLoop()) {
        Uint64 now = SDL_GetPerformanceCounter();
        float dt = (float)(now - lastTick) / SDL_GetPerformanceFrequency();
        lastTick = now;
        stateTimer += dt;
        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        if (kDown & HidNpadButton_Plus) running = false;
        if (currentState == STATE_INTRO) {
            if (stateTimer > 2.8f || (kDown & HidNpadButton_A)) {
                currentState = STATE_PROFILE;
                stateTimer = 0.0f;
            }
        } else if (currentState == STATE_PROFILE) {
            if (kDown & HidNpadButton_AnyLeft) selectedProfile = (selectedProfile - 1 + profiles.size()) % profiles.size();
            if (kDown & HidNpadButton_AnyRight) selectedProfile = (selectedProfile + 1) % profiles.size();
            if (kDown & HidNpadButton_A) {
                currentState = STATE_HOME;
                stateTimer = 0.0f;
            }
        } else if (currentState == STATE_HOME) {
            auto& activeList = (currentTab == 0) ? gameItems : mediaItems;
            if (kDown & HidNpadButton_L || kDown & HidNpadButton_R) {
                currentTab = 1 - currentTab;
                selectedItem = 0;
            }
            if (kDown & HidNpadButton_AnyLeft) selectedItem = (selectedItem - 1 + activeList.size()) % activeList.size();
            if (kDown & HidNpadButton_AnyRight) selectedItem = (selectedItem + 1) % activeList.size();
            targetBg = activeList[selectedItem].themeColor;
        }
        currentBg.r = LerpU8(currentBg.r, targetBg.r, dt * 5.0f);
        currentBg.g = LerpU8(currentBg.g, targetBg.g, dt * 5.0f);
        currentBg.b = LerpU8(currentBg.b, targetBg.b, dt * 5.0f);
        SDL_SetRenderDrawColor(renderer, currentBg.r, currentBg.g, currentBg.b, 255);
        SDL_RenderClear(renderer);
        UpdateAndDrawParticles(dt);
        if (currentState == STATE_INTRO) {
            targetBg = {6, 9, 18, 255};
            Uint8 alpha = (Uint8)std::min(255.0f, (stateTimer / 1.2f) * 255.0f);
            DrawText(fontLarge, "PLAYSTATION  NX", SCREEN_W / 2, SCREEN_H / 2 - 20, {255, 255, 255, alpha}, true);
            DrawText(fontSmall, "Pressione (A) para pular", SCREEN_W / 2, SCREEN_H - 60, {160, 180, 210, alpha}, true);
        } else if (currentState == STATE_PROFILE) {
            targetBg = {12, 18, 38, 255};
            DrawText(fontLarge, "Quem esta usando este console?", SCREEN_W / 2, 130, {255, 255, 255, 255}, true);
            DrawText(fontSmall, "Selecione um perfil para iniciar", SCREEN_W / 2, 180, {170, 190, 220, 255}, true);
            int totalW = profiles.size() * 220;
            int startX = (SCREEN_W - totalW) / 2 + 30;
            for (size_t i = 0; i < profiles.size(); i++) {
                bool sel = ((int)i == selectedProfile);
                int x = startX + i * 220;
                int y = sel ? 270 : 290;
                int size = sel ? 160 : 130;
                if (sel) DrawRoundedBox(x - 6, y - 6, size + 12, size + 12, 24, {255, 255, 255, 255});
                DrawRoundedBox(x, y, size, size, 20, profiles[i].bgColor);
                std::string initial = profiles[i].name.empty() ? "P" : profiles[i].name.substr(0, 1);
                DrawText(fontLarge, initial, x + size / 2, y + size / 2, {255, 255, 255, 255}, true);
                DrawText(fontMedium, profiles[i].name, x + size / 2, y + size + 30, sel ? SDL_Color{255,255,255,255} : SDL_Color{150,160,180,255}, true);
            }
        } else if (currentState == STATE_HOME) {
DrawText(fontMedium, "Jogos", 70, 40, (currentTab == 0) ? SDL_Color{255,255,255,255} : SDL_Color{140,150,170,255});
DrawText(fontMedium, "Midia", 175, 40, (currentTab == 1) ? SDL_Color{255,255,255,255} : SDL_Color{140,150,170,255});
u32 charge = 100;
psmGetBatteryChargePercentage(&charge);
time_t rawtime;
time(&rawtime);
struct tm* timeinfo = localtime(&rawtime);
char timeBuf[16];
strftime(timeBuf, sizeof(timeBuf), "%H:%M", timeinfo);
DrawRoundedBox(930, 36, 36, 36, 18, profiles[selectedProfile].bgColor);
DrawText(fontSmall, profiles[selectedProfile].name, 978, 44, {230, 235, 245, 255});
char statusBuf[32];
snprintf(statusBuf, sizeof(statusBuf), "%u%%   %s", charge, timeBuf);
DrawText(fontMedium, statusBuf, 1100, 40, {255, 255, 255, 255});
auto& activeList = (currentTab == 0) ? gameItems : mediaItems;
int curX = 70;
for (size_t i = 0; i < activeList.size(); i++) {
bool sel = ((int)i == selectedItem);
int cardSize = sel ? 165 : 115;
int cardY = 125;
if (sel) DrawRoundedBox(curX - 5, cardY - 5, cardSize + 10, cardSize + 10, 24, {255, 255, 255, 255});
DrawRoundedBox(curX, cardY, cardSize, cardSize, 20, activeList[i].cardColor);
if (sel) DrawText(fontMedium, activeList[i].title, curX + cardSize + 25, cardY + cardSize - 40, {255, 255, 255, 255});
curX += cardSize + 22;
}
DrawText(fontLarge, activeList[selectedItem].title, 70, 440, {255, 255, 255, 255});
DrawText(fontMedium, activeList[selectedItem].subtitle, 70, 500, {200, 215, 235, 255});
DrawRoundedBox(70, 560, 210, 52, 26, {255, 255, 255, 255});
DrawText(fontMedium, "Iniciar", 175, 586, {15, 20, 35, 255}, true);
DrawText(fontSmall, "[L/R] Trocar Aba   [D-Pad] Navegar   [+] Sair para hbmenu", 70, 665, {170, 185, 210, 255});
}
SDL_RenderPresent(renderer);
}
if (fontLarge) TTF_CloseFont(fontLarge);
if (fontMedium) TTF_CloseFont(fontMedium);
if (fontSmall) TTF_CloseFont(fontSmall);
TTF_Quit();
SDL_DestroyRenderer(renderer);
SDL_DestroyWindow(window);
SDL_Quit();
psmExit();
plExit();
romfsExit();
return 0;
}
