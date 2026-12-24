#pragma once
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <switch.h>
#include <vector>
#include <string>

enum AppState {
    STATE_INTRO,
    STATE_PROFILE,
    STATE_HOME
};

struct UserProfile {
    AccountUid uid;
    std::string name;
    SDL_Texture* avatar = nullptr;
    SDL_Color bgColor;
};

struct HomeItem {
    std::string title;
    std::string subtitle;
    SDL_Color themeColor;
    SDL_Color cardColor;
    bool isMedia;
};

struct Particle {
    float x, y, vx, vy, size, alpha;
    bool isGold;
};
