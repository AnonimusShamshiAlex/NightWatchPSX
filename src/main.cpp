// ============================================================================
//  NIGHTWATCH PSX  -  indie horror in PS1 style (C++17 + raylib)
//  Survive 10 days in an apartment after the nuclear blast.
// ============================================================================
#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"
#include "embedded_assets.h"
#include "serverlist.h"
#include <vector>
#include <string>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <algorithm>
#include <map>
#include "net.h"
#include "hostsrv.h"

// ----------------------------------------------------------------------------
//  Settings
// ----------------------------------------------------------------------------
static const int   RW = 427, RH = 240;          // internal PS1-like resolution
static const int   TOTAL_DAYS = 10;
static const float TIME_SPEED = 3.0f;           // game minutes per real second
static const int   NIGHT_START = 19 * 60;       // can go to sleep from 19:00
static const int   FORCE_SLEEP = 23 * 60;
static const int   MAX_SANITY = 3;

// How many living people (guests) must be in the flat at night, per day.
// (Original design: 2. First two days are softer so players learn the rules.)
static int needGuests(int day) { return day <= 2 ? 1 : 2; }

// ----------------------------------------------------------------------------
//  Utility
// ----------------------------------------------------------------------------
static unsigned rngState = 2463534242u;
static float nz() { rngState ^= rngState << 13; rngState ^= rngState >> 17; rngState ^= rngState << 5; return (rngState & 0xFFFF) / 32768.0f - 1.0f; }
static float frand() { return GetRandomValue(0, 10000) / 10000.0f; }
static Color Col(int r, int g, int b, int a = 255) { return Color{ (unsigned char)r, (unsigned char)g, (unsigned char)b, (unsigned char)a }; }

// box with material id stored in alpha (see world.fs)
// 255 plain/checker-floor(>245)  240 wallpaper  235 tiles  230 wood  220 ceiling  200 emissive  190 window
static void B(float cx, float cy, float cz, float w, float h, float l, int r, int g, int b, int m = 254)
{
    DrawCube(Vector3{ cx, cy, cz }, w, h, l, Col(r, g, b, m));
}
static const int M_GRASS = 180, M_HEDGE = 170, M_STONE = 160, M_DIRT = 150;
static const int M_PLAIN = 254, M_FLOOR = 250, M_PAPER = 240, M_TILE = 235, M_WOOD = 230, M_CEIL = 220, M_EMIT = 200, M_WIN = 190;

static std::string rep(std::string s, const std::string& what, const std::string& with)
{
    size_t p = s.find(what);
    while (p != std::string::npos) { s.replace(p, what.size(), with); p = s.find(what, p + with.size()); }
    return s;
}

// ----------------------------------------------------------------------------
//  Globals: rendering / audio
// ----------------------------------------------------------------------------
static RenderTexture2D rt;
static Shader worldSh, postSh;
static int lViewPos, lLpos, lLcol, lTime, lLightning, lRes, lAmb, lFogK, lFogCol;
static int pTime, pGlitch, pFlash, pTint, pRes;
static Font font;

static Music mRain, mDrone, mWind;
static Sound sTick1, sTick2, sKnock, sThump, sShutter, sScare, sStep, sCreak, sThunder, sBlip, sWhisper, sShot, sPump, sEmpty, sHurt, sCoin, sAlarm, sBoom, sChirp, sBleat, sSiren, sGroan;

template <class F> static Sound mk(float secs, F gen, int sr = 22050)
{
    int n = (int)(secs * sr);
    short* d = (short*)malloc(n * sizeof(short));
    for (int i = 0; i < n; i++) { float t = (float)i / sr; float v = gen(t, i); v = Clamp(v, -1.0f, 1.0f); d[i] = (short)(v * 30000); }
    Wave w; w.frameCount = n; w.sampleRate = sr; w.sampleSize = 16; w.channels = 1; w.data = d;
    Sound s = LoadSoundFromWave(w);
    UnloadWave(w);
    return s;
}

template <class F> static Music mkMusic(float secs, F gen, int sr = 22050)
{
    // seamless looping stream built in memory as a WAV file (no gaps / clicks)
    int n = (int)(secs * sr), fade = sr / 2;
    std::vector<float> x(n + fade);
    for (int i = 0; i < n + fade; i++) x[i] = gen((float)i / sr, i);
    int dataSize = n * 2, total = 44 + dataSize;
    unsigned char* b = (unsigned char*)malloc(total);
    auto w32 = [&](int o, unsigned v) { b[o] = v & 255; b[o + 1] = (v >> 8) & 255; b[o + 2] = (v >> 16) & 255; b[o + 3] = (v >> 24) & 255; };
    auto w16 = [&](int o, unsigned v) { b[o] = v & 255; b[o + 1] = (v >> 8) & 255; };
    memcpy(b, "RIFF", 4); w32(4, 36 + dataSize); memcpy(b + 8, "WAVEfmt ", 8); w32(16, 16); w16(20, 1); w16(22, 1);
    w32(24, sr); w32(28, sr * 2); w16(32, 2); w16(34, 16); memcpy(b + 36, "data", 4); w32(40, dataSize);
    for (int i = 0; i < n; i++) {
        float v = x[i];
        if (i < fade) { float k = (float)i / fade; v = x[i] * k + x[n + i] * (1.0f - k); }
        short sv = (short)(Clamp(v, -1.0f, 1.0f) * 30000);
        w16(44 + i * 2, (unsigned short)sv);
    }
    Music m = LoadMusicStreamFromMemory(".wav", b, total);   // buffer must stay alive
    m.looping = true;
    return m;
}

static void buildSounds()
{
    const float PI2 = 6.2831853f;
    // very soft brown-noise rain (no hiss), wind, low drone
    { float y = 0; mRain = mkMusic(6.0f, [&](float, int) { float w = nz(); y += (w - y) * 0.03f; return y * 3.0f; }); }
    { float y = 0; mWind = mkMusic(8.0f, [&](float t, int) { float w = nz(); y += (w - y) * 0.012f; return y * 9.0f * (0.55f + 0.45f * sinf(PI2 * t / 8.0f)); }); }
    mDrone = mkMusic(6.0f, [&](float t, int) { return (sinf(PI2 * 54.0f * t) * 0.35f + sinf(PI2 * 55.5f * t) * 0.3f + sinf(PI2 * 81.0f * t) * 0.15f + sinf(PI2 * 0.5f * t) * 0.1f) * 0.6f; });
    sTick1 = mk(0.12f, [&](float t, int) { return (sinf(PI2 * 2100.0f * t) * 0.6f + nz() * 0.4f) * expf(-t * 70.0f); });
    sTick2 = mk(0.12f, [&](float t, int) { return (sinf(PI2 * 1500.0f * t) * 0.6f + nz() * 0.4f) * expf(-t * 70.0f); });
    // loud heavy knock on a metal door: deep thump + sharp click + ring
    sKnock = mk(0.55f, [&](float t, int) {
        float f = 95.0f - 60.0f * t;
        float thump = sinf(PI2 * f * t) * expf(-t * 18.0f);
        float click = (nz() * 0.7f + sinf(PI2 * 430.0f * t) * 0.6f) * expf(-t * 55.0f);
        float ring = sinf(PI2 * 190.0f * t) * expf(-t * 22.0f) * 0.5f + sinf(PI2 * 610.0f * t) * expf(-t * 30.0f) * 0.25f;
        return tanhf((thump * 1.7f + click * 1.1f + ring) * 2.4f); });
    { float y = 0; sThump = mk(0.9f, [&](float t, int) { float w = nz(); y += (w - y) * 0.08f; return (sinf(PI2 * 48.0f * t) + y * 1.5f) * expf(-t * 5.0f); }); }
    sShutter = mk(0.2f, [&](float t, int) { float a = nz() * expf(-t * 90.0f); float b2 = t > 0.08f ? nz() * expf(-(t - 0.08f) * 80.0f) : 0.0f; return (a + b2) * 0.8f; });
    { float ph = 0; sScare = mk(1.3f, [&](float t, int) { float f = 900.0f * expf(-t * 2.2f) + 90.0f; ph += PI2 * f / 22050.0f; float s2 = (ph - floorf(ph / PI2) * PI2) / PI2 * 2.0f - 1.0f; return (s2 * 0.5f + nz() * 0.7f) * expf(-t * 1.6f); }); }
    { float y = 0; sStep = mk(0.14f, [&](float t, int) { float w = nz(); y += (w - y) * 0.05f; return y * 2.4f * expf(-t * 30.0f); }); }
    sCreak = mk(0.9f, [&](float t, int) { float f = 190.0f - 40.0f * t + 12.0f * sinf(PI2 * 17.0f * t); return (sinf(PI2 * f * t) * 0.4f + nz() * 0.1f * sinf(PI2 * 30.0f * t)) * sinf(3.14159f * t / 0.9f); });
    { float y = 0; sThunder = mk(3.2f, [&](float t, int) { float w = nz(); y += (w - y) * 0.025f; return y * 7.0f * expf(-t * 1.1f) * fminf(1.0f, t * 6.0f); }); }
    { float y = 0; sBoom = mk(2.4f, [&](float t, int) { float w = nz(); y += (w - y) * 0.015f; return (y * 9.0f + sinf(PI2 * 38.0f * t) * 0.6f) * expf(-t * 1.7f) * fminf(1.0f, t * 20.0f); }); }
    sBlip = mk(0.07f, [&](float t, int) { return sinf(PI2 * 700.0f * t) * 0.4f * expf(-t * 35.0f); });
    sWhisper = mk(1.6f, [&](float t, int) { return (sinf(PI2 * 130.0f * t) * 0.3f + sinf(PI2 * 133.0f * t) * 0.3f) * sinf(3.14159f * t / 1.6f); });
    { float y = 0; sShot = mk(0.9f, [&](float t, int) { float w = nz(); y += (w - y) * 0.2f; float boom = sinf(PI2 * 58.0f * t) * expf(-t * 9.0f) * 1.4f; float crack = w * expf(-t * 18.0f) * 1.2f; float tail = y * expf(-t * 4.0f) * 0.8f; return tanhf((boom + crack + tail) * 1.8f); }); }
    sPump = mk(0.45f, [&](float t, int) { float a = nz() * expf(-t * 80.0f); float b2 = t > 0.22f ? nz() * expf(-(t - 0.22f) * 60.0f) : 0.0f; return (a + b2) * 0.7f + sinf(PI2 * 220.0f * t) * 0.15f * expf(-t * 30.0f); });
    sEmpty = mk(0.1f, [&](float t, int) { return nz() * expf(-t * 90.0f) * 0.6f; });
    sHurt = mk(0.35f, [&](float t, int) { return tanhf((sinf(PI2 * 80.0f * t) * expf(-t * 12.0f) * 1.2f + nz() * expf(-t * 40.0f) * 0.5f) * 1.5f); });
    sCoin = mk(0.3f, [&](float t, int) { float a = sinf(PI2 * 1500.0f * t) * expf(-t * 14.0f) * 0.3f; float b2 = t > 0.08f ? sinf(PI2 * 2000.0f * (t - 0.08f)) * expf(-(t - 0.08f) * 14.0f) * 0.3f : 0.0f; return a + b2; });
    sChirp = mk(0.25f, [&](float t, int) { float f = 2600.0f + 900.0f * sinf(PI2 * 18.0f * t) - 1200.0f * t; return sinf(PI2 * f * t) * 0.25f * sinf(3.14159f * t / 0.25f); });
    { float ph = 0; sBleat = mk(0.7f, [&](float t, int) { float f = 300.0f + 30.0f * sinf(PI2 * 22.0f * t) - 60.0f * t; ph += PI2 * f / 22050.0f; float sv = (ph - floorf(ph / PI2) * PI2) / PI2 * 2.0f - 1.0f; return sv * 0.28f * sinf(3.14159f * t / 0.7f); }); }
    { float ph = 0; sSiren = mk(4.5f, [&](float t, int) { float f = 650.0f + 280.0f * sinf(PI2 * t / 2.2f); ph += PI2 * f / 22050.0f; return sinf(ph) * 0.35f * fminf(1.0f, t * 3.0f); }); }
    { float ph = 0; sGroan = mk(0.9f, [&](float t, int) { float f = 90.0f + 25.0f * sinf(PI2 * 3.0f * t) - 20.0f * t; ph += PI2 * f / 22050.0f; float sv = (ph - floorf(ph / PI2) * PI2) / PI2 * 2.0f - 1.0f; return (sv * 0.5f + nz() * 0.25f) * sinf(3.14159f * t / 0.9f) * 0.7f; }); }
    sAlarm = mk(1.8f, [&](float t, int) { int seg = (int)(t / 0.18f); float f = (seg % 2) ? 1250.0f : 1600.0f; float env = (fmodf(t, 0.18f) < 0.16f) ? 1.0f : 0.0f; float sv = sinf(PI2 * f * t); sv = sv > 0 ? 1.0f : -1.0f; return sv * 0.15f * env * (t < 1.6f ? 1.0f : 0.0f); });
}

// ----------------------------------------------------------------------------
//  World layout
// ----------------------------------------------------------------------------
enum Loc { L_FLAT, L_STAIRS, L_STREET, L_SHOP, L_FARM, L_HOUSE, L_BASE, L_FOREST, L_MAZE, L_CASTLE, L_CITY, L_REALM, L_MC };
static Loc loc = L_FLAT;
static int floorNo = 7;
enum Room { R_COR = 0, R_KIT = 1, R_BED = 2, R_BATH = 3 };
struct Rect { float x1, z1, x2, z2; };

static const Rect WALK[] = {
    { -1.2f, -5.0f, 1.2f, 3.0f },    // corridor
    { 1.2f, -5.0f, 5.2f, -1.0f },    // kitchen
    { -3.4f, -5.0f, -1.2f, -1.4f },  // bathroom
    { -5.0f, -1.4f, -1.2f, 3.0f },   // bedroom
    { 0.5f, -3.5f, 1.9f, -2.5f },    // kitchen doorway
    { -1.9f, -4.0f, -0.5f, -3.2f },  // bathroom doorway
    { -1.9f, 0.5f, -0.5f, 1.5f },    // bedroom doorway
};
static const Rect OBST[] = {
    { 1.8f, -4.95f, 3.2f, -4.35f },   // kitchen counter
    { 3.3f, -4.95f, 3.9f, -4.35f },   // stove
    { 4.25f, -4.95f, 4.95f, -4.25f }, // fridge
    { 2.55f, -2.9f, 3.85f, -2.1f },   // table
    { -4.85f, 0.65f, -3.35f, 2.75f }, // bed
    { -3.15f, -1.3f, -1.65f, -0.6f }, // desk
    { -2.6f, 2.45f, -1.4f, 2.95f },   // wardrobe
    { -3.2f, -4.9f, -2.8f, -4.3f },   // toilet
    { -1.95f, -4.95f, -1.45f, -4.55f }, // sink
    { -3.3f, -2.35f, -1.7f, -1.55f }, // bathtub
    { -1.2f, -4.9f, -0.75f, -4.3f },  // shoe rack
};
static bool walkableFlat(float x, float z)
{
    const float m = 0.25f;
    bool ok = false;
    for (auto& r : WALK) if (x > r.x1 + m && x < r.x2 - m && z > r.z1 + m && z < r.z2 - m) { ok = true; break; }
    if (!ok) return false;
    for (auto& o : OBST) if (x > o.x1 - m && x < o.x2 + m && z > o.z1 - m && z < o.z2 + m) return false;
    return true;
}
static int roomOfFlat(float x, float z)
{
    if (x > 1.2f && z < -1.0f) return R_KIT;
    if (x < -1.2f) return (z < -1.4f) ? R_BATH : R_BED;
    return R_COR;
}

// ---- street / shop data ----
struct Car { float x, z; int yaw, col; };
static const int NCARS = 10;
static const Car CARS[NCARS] = { { 48, -4, 0, 0 }, { 55, 5, 180, 1 }, { 63, 0, 90, 2 }, { 74, -6, 0, 3 }, { 80, 2, 180, 4 }, { 86, -3, 90, 1 }, { 86, 4, 90, 0 }, { 52, 14, 0, 2 }, { 66, -14, 180, 3 }, { 58, -16, 0, 4 } };
static const Color CAR_COL[5] = { Color{ 125, 40, 35, 255 }, Color{ 60, 75, 95, 255 }, Color{ 150, 140, 100, 255 }, Color{ 70, 82, 60, 255 }, Color{ 165, 165, 170, 255 } };
static const Rect RUBBLE[4] = { { 50.5f, -13.5f, 53.5f, -10.5f }, { 68.0f, 11.5f, 72.0f, 14.5f }, { 82.0f, -14.0f, 86.0f, -11.0f }, { 44.0f, 9.0f, 47.0f, 12.0f } };
static const float RUBH[4] = { 1.0f, 1.3f, 1.5f, 0.8f };
static const float BARREL[3][2] = { { 45, -12 }, { 58, 12 }, { 81, 8 } };
static const float LAMP[4][2] = { { 46, -8.5f }, { 60, 8.5f }, { 74, -8.5f }, { 86, 8.5f } };

static bool walkStreet(float x, float z)
{
    const float m = 0.3f;
    if (!(x > 40 + m && x < 90 - m && z > -20 + m && z < 20 - m)) return false;
    for (int i = 0; i < NCARS; i++) {
        bool h = (CARS[i].yaw % 180) == 0;
        float hx = h ? 2.1f : 0.95f, hz = h ? 0.95f : 2.1f;
        if (fabsf(x - CARS[i].x) < hx + m && fabsf(z - CARS[i].z) < hz + m) return false;
    }
    for (auto& r : RUBBLE) if (x > r.x1 - m && x < r.x2 + m && z > r.z1 - m && z < r.z2 + m) return false;
    for (auto& b : BARREL) if (fabsf(x - b[0]) < 0.5f + m && fabsf(z - b[1]) < 0.5f + m) return false;
    for (auto& l : LAMP) if (fabsf(x - l[0]) < 0.2f + m && fabsf(z - l[1]) < 0.2f + m) return false;
    return true;
}

// ---- dream worlds data ----
static const float FTREE[14][2] = { { 215, -20 }, { 222, 10 }, { 205, 40 }, { 275, -25 }, { 290, 15 }, { 270, 45 }, { 235, -45 }, { 260, -50 }, { 300, -40 }, { 212, -55 }, { 288, -8 }, { 225, 25 }, { 198, 5 }, { 280, 52 } };
static const Rect FENCE[5] = { { 236, 21.9f, 240, 22.1f }, { 244, 21.9f, 248, 22.1f }, { 235.9f, 22, 236.1f, 32 }, { 247.9f, 22, 248.1f, 32 }, { 236, 31.9f, 248, 32.1f } };
static float TREE[130][3];
static int NTREE = 0;
static std::vector<Rect> mazeWalls;
static float hillH(float x, float z)
{
    const float S[5] = { 20, 17, 14, 11, 8 }; float h = 0;
    for (int k = 0; k < 5; k++) if (fabsf(x - 250) < S[k] && fabsf(z) < S[k]) h = 0.5f * (k + 1);
    return h;
}

// ---- infinite road: themed realms ----
static const float RX0 = 1000.0f;
enum { F_CROOK = 1, F_RAIN = 2, F_SNOW = 4, F_TOWER = 8, F_SIL = 16, F_GRAVE = 32, F_FIRE = 64, F_NEON = 128, F_DENSE = 256 };
struct Theme { const char* name; Color sky; Vector3 fogC; float fogK; Vector3 amb; Vector3 sun; Color ground; int gmat; Color bld; Vector3 lamp; int flags; };
static const Theme THEMES[7] = {
    { "Кривой город", { 22, 34, 52, 255 }, { 0.09f, 0.14f, 0.21f }, 0.022f, { 0.15f, 0.2f, 0.3f }, { 0, 0, 0 }, { 58, 68, 80, 255 }, 207, { 42, 58, 78, 255 }, { 2.6f, 3.4f, 4.4f }, F_CROOK | F_RAIN | F_TOWER | F_SIL },
    { "Зелёный туман", { 78, 98, 72, 255 }, { 0.30f, 0.40f, 0.28f }, 0.03f, { 0.22f, 0.3f, 0.2f }, { 0, 0, 0 }, { 34, 54, 48, 255 }, 254, { 58, 76, 56, 255 }, { 3.6f, 3.4f, 1.6f }, F_CROOK },
    { "Завод", { 60, 28, 18, 255 }, { 0.28f, 0.12f, 0.07f }, 0.028f, { 0.22f, 0.1f, 0.07f }, { 0, 0, 0 }, { 52, 46, 42, 255 }, 207, { 72, 60, 54, 255 }, { 4.0f, 2.0f, 0.7f }, F_FIRE },
    { "Шоссе на закате", { 230, 140, 90, 255 }, { 0.9f, 0.55f, 0.35f }, 0.01f, { 0.5f, 0.4f, 0.35f }, { 1.0f, 0.6f, 0.3f }, { 84, 84, 90, 255 }, 207, { 140, 100, 80, 255 }, { 0, 0, 0 }, F_DENSE },
    { "Ледяная пустошь", { 180, 215, 240, 255 }, { 0.75f, 0.85f, 0.95f }, 0.012f, { 0.5f, 0.55f, 0.65f }, { 0.8f, 0.9f, 1.0f }, { 225, 232, 245, 255 }, 212, { 150, 190, 220, 255 }, { 0, 0, 0 }, F_CROOK | F_SNOW },
    { "Неоновый квартал", { 14, 6, 28, 255 }, { 0.07f, 0.03f, 0.14f }, 0.025f, { 0.12f, 0.08f, 0.2f }, { 0, 0, 0 }, { 30, 28, 40, 255 }, 207, { 44, 32, 74, 255 }, { 3.4f, 0.8f, 3.0f }, F_RAIN | F_NEON },
    { "Туманное кладбище", { 60, 66, 76, 255 }, { 0.35f, 0.38f, 0.45f }, 0.035f, { 0.18f, 0.2f, 0.24f }, { 0, 0, 0 }, { 40, 60, 45, 255 }, 180, { 80, 84, 92, 255 }, { 1.8f, 2.6f, 3.6f }, F_GRAVE } };
static int realmIdx = 0, realmMax = -1, kills = 0, totalKills = 0;
struct RCar { float x, z; int yaw, col; };
struct RBld { float x, z, w, d, h, lean; };
struct RLamp { float x, z; };
struct Pick { Loc loc; float x, z; int type, id; bool taken; };
static std::vector<RCar> rcars; static std::vector<RBld> rblds; static std::vector<RLamp> rlamps; static std::vector<Pick> picks;
struct CarDef { Loc loc; float x, z; int yaw, col; };
static const CarDef CARS2[8] = { { L_FARM, 212, 8, 0, 1 }, { L_FARM, 282, -32, 90, 4 }, { L_FOREST, 352, -32, 0, 0 }, { L_FOREST, 396, 26, 90, 3 }, { L_FOREST, 372, 2, 180, 2 }, { L_MAZE, 468, 12, 90, 1 }, { L_MAZE, 468, -12, 90, 3 }, { L_CASTLE, 494, 6, 0, 4 } };
static float rh(int i, int k) { float v = sinf((i * 1.37f + realmIdx * 17.1f) * 12.9898f + k * 78.233f) * 43758.5453f; return v - floorf(v); }

static void generateRealm()
{
    const Theme& th = THEMES[realmIdx % 7];
    rcars.clear(); rblds.clear(); rlamps.clear();
    picks.erase(std::remove_if(picks.begin(), picks.end(), [](const Pick& pk) { return pk.loc == L_REALM; }), picks.end());
    int nc = (th.flags & F_DENSE) ? 46 : 22;
    for (int i = 0; i < nc * 2; i++) {
        if ((int)rcars.size() >= nc) break;
        float x = RX0 + 16 + rh(i, 1) * 226, z = -13 + rh(i, 2) * 26; bool ok = true;
        for (auto& c : rcars) if (fabsf(c.x - x) < 5.5f && fabsf(c.z - z) < 4.5f) ok = false;
        if (ok) rcars.push_back(RCar{ x, z, rh(i, 3) < 0.5f ? 0 : 90, (int)(rh(i, 4) * 5) % 5 });
    }
    if (th.flags & F_GRAVE) {
        for (int i = 0; i < 110; i++) { float sd = rh(i, 5) < 0.5f ? -1.0f : 1.0f; rblds.push_back(RBld{ RX0 + 6 + rh(i, 6) * 250, sd * (3.5f + rh(i, 7) * 20), 0.8f, 0.25f, 0.9f + rh(i, 8) * 0.9f, (rh(i, 9) - 0.5f) * 14 }); }
        for (int i = 0; i < 24; i++) { float sd = i % 2 ? -1.0f : 1.0f; rblds.push_back(RBld{ RX0 + 10 + rh(i, 10) * 240, sd * (18 + rh(i, 11) * 6), 0.5f, 0.5f, 7 + rh(i, 12) * 4, (rh(i, 13) - 0.5f) * 10 }); }
    } else {
        for (int sd = -1; sd <= 1; sd += 2) {
            float u = -8;
            for (int k = 0; u < 275; k++) {
                float w = 9 + rh(k + sd * 50, 14) * 6, d = 10 + rh(k + sd * 50, 15) * 8, h = 12 + rh(k + sd * 50, 16) * 28;
                float lean = (th.flags & F_CROOK) ? sd * (3 + rh(k + sd * 50, 17) * 7) : 0;
                rblds.push_back(RBld{ RX0 + u + w / 2, sd * (19.0f + d / 2), w, d, h, lean });
                u += w + 1.0f + rh(k + sd * 50, 18) * 3;
            }
        }
    }
    if (th.lamp.x > 0) for (int k = 0; k < 13; k++) { rlamps.push_back(RLamp{ RX0 + 14 + k * 20.0f, 11 }); rlamps.push_back(RLamp{ RX0 + 24 + k * 20.0f, -11 }); }
    // pickups
    for (int i = 0; i < 2; i++) picks.push_back(Pick{ L_REALM, RX0 + 60 + i * 105.0f + rh(i, 20) * 20, -8 + rh(i, 21) * 16, 0, (int)(rh(i + realmIdx, 22) * 7) % 7, false });
    for (int i = 0; i < 5; i++) picks.push_back(Pick{ L_REALM, RX0 + 30 + i * 45.0f + rh(i, 23) * 20, -12 + rh(i, 24) * 24, 1, (int)(rh(i, 25) * 4) % 4, false });
    for (int i = 0; i < 3; i++) picks.push_back(Pick{ L_REALM, RX0 + 50 + i * 80.0f + rh(i, 26) * 20, -12 + rh(i, 27) * 24, 2, 0, false });
    for (int i = 0; i < 3; i++) picks.push_back(Pick{ L_REALM, RX0 + 40 + i * 70.0f + rh(i, 28) * 20, -12 + rh(i, 29) * 24, 3, 0, false });
}

struct Weapon { const char* name; float dmg; int pellets; float spread, rate; int mag; float reload; int ammoType; bool autof; float range; bool pierce; float kick, snd, vol; };
static const Weapon WEAPONS[7] = {
    { "Пистолет", 26, 1, 0.012f, 0.26f, 12, 1.1f, 0, false, 40, false, 0.020f, 1.5f, 0.55f },
    { "Дробовик", 24, 7, 0.060f, 0.85f, 6, 1.8f, 1, false, 24, false, 0.070f, 1.0f, 1.0f },
    { "Револьвер", 80, 1, 0.010f, 0.60f, 6, 1.8f, 3, false, 50, false, 0.060f, 0.85f, 1.0f },
    { "Пистолет-пулемёт", 15, 1, 0.030f, 0.075f, 30, 1.4f, 0, true, 35, false, 0.010f, 1.7f, 0.5f },
    { "Автомат", 24, 1, 0.020f, 0.10f, 30, 1.7f, 2, true, 60, false, 0.014f, 1.25f, 0.7f },
    { "Пулемёт", 22, 1, 0.035f, 0.065f, 80, 3.2f, 2, true, 55, false, 0.010f, 1.1f, 0.8f },
    { "Снайперская винтовка", 150, 1, 0.002f, 1.1f, 5, 2.2f, 3, false, 120, true, 0.070f, 0.7f, 1.0f } };
static bool hasW[7]; static int magW[7]; static int ammoRes[4]; static int curW = 1;
#define shells ammoRes[1]
#define loaded magW[curW]
static void initWeapons() { for (int i = 0; i < 7; i++) { hasW[i] = false; magW[i] = 0; } for (int i = 0; i < 4; i++) ammoRes[i] = 0; hasW[1] = true; magW[1] = 6; ammoRes[1] = 6; curW = 1; }
static void initPicks()
{
    picks.clear();
    auto add = [&](Loc l, float x, float z, int t, int id) { picks.push_back(Pick{ l, x, z, t, id, false }); };
    add(L_STREET, 66, -9.5f, 0, 0); add(L_STREET, 84, 12, 2, 0); add(L_STREET, 55, 11, 1, 1);
    add(L_FARM, 240, 40, 1, 0); add(L_HOUSE, 283, 2.3f, 0, 2); add(L_HOUSE, 286.5f, 1.5f, 3, 0);
    add(L_FOREST, 346, -9, 0, 3); add(L_FOREST, 372, -12, 1, 0); add(L_FOREST, 400, 22, 2, 0);
    add(L_MAZE, 444, 0, 0, 4); add(L_MAZE, 436, -14, 1, 2); add(L_CASTLE, 497, -5, 0, 5); add(L_CASTLE, 486, 0, 1, 2);
    add(L_CITY, 84, 10, 0, 6); add(L_CITY, 70, -10, 1, 3);
}

static void buildWorlds()
{
    // forest trees
    NTREE = 0;
    for (int i = 0; i < 130; i++) {
        float x = 336 + (sinf(i * 12.9898f) * 43758.5453f - floorf(sinf(i * 12.9898f) * 43758.5453f)) * 88;
        float z = -50 + (sinf(i * 78.233f) * 12345.678f - floorf(sinf(i * 78.233f) * 12345.678f)) * 100;
        float sc = 1.6f + (sinf(i * 3.7f) * 0.5f + 0.5f) * 1.2f;
        if (fabsf(x - 332) < 5 && fabsf(z) < 5) continue;
        if (fabsf(x - 427) < 6 && fabsf(z) < 6) continue;
        bool near2 = false; for (auto& c : CARS2) if (c.loc == L_FOREST && fabsf(x - c.x) < 5 && fabsf(z - c.z) < 5) near2 = true;
        if (near2 || (fabsf(x - 346) < 3 && fabsf(z + 9) < 3) || (fabsf(x - 372) < 3 && fabsf(z + 12) < 3) || (fabsf(x - 400) < 3 && fabsf(z - 22) < 3)) continue;
        TREE[NTREE][0] = x; TREE[NTREE][1] = z; TREE[NTREE][2] = sc; NTREE++;
    }
    // hedge maze 11x11, cell 4m, x 422..466, z -22..22
    const int N = 11; bool vis[N][N] = {}, ro[N][N] = {}, dn[N][N] = {};
    unsigned seed = 90210u; auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) & 0xFFFF; };
    std::vector<std::pair<int, int>> stack; stack.push_back({ 5, 0 }); vis[5][0] = true;
    while (!stack.empty()) {
        int r = stack.back().first, c = stack.back().second;
        int nb[4][2], n = 0;
        if (r > 0 && !vis[r - 1][c]) { nb[n][0] = r - 1; nb[n][1] = c; n++; }
        if (r < N - 1 && !vis[r + 1][c]) { nb[n][0] = r + 1; nb[n][1] = c; n++; }
        if (c > 0 && !vis[r][c - 1]) { nb[n][0] = r; nb[n][1] = c - 1; n++; }
        if (c < N - 1 && !vis[r][c + 1]) { nb[n][0] = r; nb[n][1] = c + 1; n++; }
        if (n == 0) { stack.pop_back(); continue; }
        int k = rnd() % n, nr = nb[k][0], nc = nb[k][1];
        if (nr == r - 1) dn[nr][nc] = true; else if (nr == r + 1) dn[r][c] = true;
        else if (nc == c - 1) ro[nr][nc] = true; else ro[r][c] = true;
        vis[nr][nc] = true; stack.push_back({ nr, nc });
    }
    mazeWalls.clear();
    for (int r = 0; r < N; r++) for (int c = 0; c < N; c++) {
        float x0 = 422.0f + 4 * c, z0 = -22.0f + 4 * r;
        if (c < N - 1 && !ro[r][c]) mazeWalls.push_back(Rect{ x0 + 4 - 0.4f, z0 - 0.4f, x0 + 4 + 0.4f, z0 + 4 + 0.4f });
        if (r < N - 1 && !dn[r][c]) mazeWalls.push_back(Rect{ x0 - 0.4f, z0 + 4 - 0.4f, x0 + 4 + 0.4f, z0 + 4 + 0.4f });
        if (r == 0) mazeWalls.push_back(Rect{ x0 - 0.4f, -22.4f, x0 + 4.4f, -21.6f });
        if (r == N - 1) mazeWalls.push_back(Rect{ x0 - 0.4f, 21.6f, x0 + 4.4f, 22.4f });
        if (r != 5 && c == 0) mazeWalls.push_back(Rect{ 421.6f, z0 - 0.4f, 422.4f, z0 + 4.4f });
        if (r != 5 && c == N - 1) mazeWalls.push_back(Rect{ 465.6f, z0 - 0.4f, 466.4f, z0 + 4.4f });
    }
}
static const Rect CASTLE_COL[4] = { { 484.4f, -3.6f, 485.6f, -2.4f }, { 494.4f, -3.6f, 495.6f, -2.4f }, { 484.4f, 2.4f, 485.6f, 3.6f }, { 494.4f, 2.4f, 495.6f, 3.6f } };
static bool walkDream(float x, float z)
{
    const float m = 0.3f;
    for (auto& c : CARS2) if (c.loc == loc) { bool h = (c.yaw % 180) == 0; float hx = h ? 2.1f : 0.95f, hz = h ? 0.95f : 2.1f; if (fabsf(x - c.x) < hx + m && fabsf(z - c.z) < hz + m) return false; }
    switch (loc) {
    case L_FARM:
        if (!(x > 192 + m && x < 308 - m && z > -68 + m && z < 68 - m)) return false;
        if (x > 243 - m && x < 249 + m && z > -3 - m && z < 3 + m) return false;
        for (auto& r : FENCE) if (x > r.x1 - m && x < r.x2 + m && z > r.z1 - m && z < r.z2 + m) return false;
        for (auto& t : FTREE) if (fabsf(x - t[0]) < 0.6f + m && fabsf(z - t[1]) < 0.6f + m) return false;
        return true;
    case L_HOUSE:
        if (!(x > 280 + m && x < 288 - m && z > -3 + m && z < 3 - m)) return false;
        if (x > 282.5f - m && x < 285.5f + m && z > -1.2f - m && z < 0.2f + m) return false;
        if (x > 280 - m && x < 282 + m && z > 0.8f - m && z < 3 + m) return false;
        if (x > 286.6f - m && x < 288 + m && z > -3 - m && z < -1.6f + m) return false;
        return true;
    case L_BASE: return x > 300 + m && x < 306 - m && z > -3 + m && z < 3 - m;
    case L_FOREST:
        if (!(x > 325 + m && x < 435 - m && z > -55 + m && z < 55 - m)) return false;
        for (int i = 0; i < NTREE; i++) if (fabsf(x - TREE[i][0]) < 0.5f + m && fabsf(z - TREE[i][1]) < 0.5f + m) return false;
        return true;
    case L_MAZE:
        if (!(x > 418.3f && x < 469.7f && z > -21.7f && z < 21.7f)) return false;
        for (auto& r : mazeWalls) if (x > r.x1 - m && x < r.x2 + m && z > r.z1 - m && z < r.z2 + m) return false;
        return true;
    case L_CASTLE:
        if (!(x > 480 + m && x < 500 - m && z > -10 + m && z < 10 - m)) return false;
        for (auto& r : CASTLE_COL) if (x > r.x1 - m && x < r.x2 + m && z > r.z1 - m && z < r.z2 + m) return false;
        return true;
    case L_REALM:
        if (!(x > RX0 + 0.5f && x < RX0 + 259.5f && z > -16.5f && z < 16.5f)) return false;
        for (auto& c : rcars) { bool h = (c.yaw % 180) == 0; float hx = h ? 2.1f : 0.95f, hz = h ? 0.95f : 2.1f; if (fabsf(x - c.x) < hx + m && fabsf(z - c.z) < hz + m) return false; }
        return true;
    default: return true;
    }
}

static bool walkable(float x, float z)
{
    const float m = 0.3f;
    if (loc >= L_FARM && loc != L_CITY) return walkDream(x, z);
    if (loc == L_CITY) return walkStreet(x, z);
    switch (loc) {
    case L_FLAT: return walkableFlat(x, z);
    case L_STAIRS: return x > 20 + m && x < 24.5f - m && z > -6 + m && z < 2.5f - m;
    case L_STREET: return walkStreet(x, z);
    case L_SHOP:
        if (!(x > 120 + m && x < 127 - m && z > -4.5f + m && z < 3.0f - m)) return false;
        if (x > 121 - m && x < 126 + m && z > -2.3f - m && z < -1.5f + m) return false;
        if (x > 121.6f - m && x < 122.4f + m && z > -m && z < 1.6f + m) return false;
        if (x > 124.6f - m && x < 125.4f + m && z > -m && z < 1.6f + m) return false;
        return true;
    }
    return true;
}
static int roomOf(float x, float z)
{
    if (loc == L_STREET) return 4;
    if (loc == L_SHOP) return 5;
    if (loc == L_STAIRS) return 6;
    if (loc != L_FLAT) return 7;
    return roomOfFlat(x, z);
}

// ----------------------------------------------------------------------------
//  Game data
// ----------------------------------------------------------------------------
enum State { ST_MENU, ST_INTRO, ST_PLAY, ST_DOOR, ST_PC, ST_NIGHT, ST_OVER, ST_END, ST_PAUSE, ST_SHOP, ST_SETTINGS, ST_MCUI, ST_ONLINE };
enum AType { A_SHADOW = 0, A_HAND = 1, A_FRIDGE = 2, A_CAR = 3 };
static const char* ANAME[] = { "Тёмный силуэт с красными глазами", "Кровавый отпечаток ладони", "Холодильник, открывшийся сам", "Пустая машина с горящими фарами" };

struct Guest {
    std::string name;
    bool mutant = false, alive = true;
    int skin = 0, hair = 0, shirt = 0, spot = 0;
    float tell = 0, patience = 120.0f;
    std::string ans[4];
    bool asked[4] = { false, false, false, false };
};
struct Anom { int type, room; float x, z, life; int orient; };
struct Photo { int type, day; };

static const Color SKIN[] = { Col(232, 190, 160), Col(210, 160, 120), Col(170, 120, 85), Col(120, 80, 55), Col(240, 205, 180) };
static const Color HAIR[] = { Col(30, 22, 15), Col(70, 45, 25), Col(140, 110, 60), Col(185, 185, 185), Col(12, 12, 12) };
static const Color SHIRT[] = { Col(110, 50, 50), Col(50, 80, 105), Col(80, 90, 55), Col(120, 108, 62), Col(70, 70, 82) };
static const char* NAMES[] = { "Антон", "Марина", "Игорь", "Лена", "Павел", "Ольга", "Тимур", "Саша", "Дима", "Катя", "Сергей", "Аня", "Руслан", "Вера", "Борис", "Ксения", "Глеб", "Юля", "Олег", "Нина" };

static const char* H0[] = {
    "Я %s, живу этажом ниже. Мы пересекались у лифта. Пожалуйста, впустите, там дождь…",
    "Меня зовут %s. Работаю в аптеке на углу. Мне некуда идти.",
    "%s. Квартира сорок семь. Нашу дверь вынесло ударной волной, я бегу уже час.",
    "Это %s из соседнего подъезда. Я умею чинить почти всё, вам пригодится.",
    "Я %s. Возвращаюсь с ночной смены. Небо вспыхнуло прямо над головой." };
static const char* H1[] = {
    "С улицы. Сидел в подвале, пока дождь не усилился. Теперь там вода.",
    "Из сорок девятой. Там… лучше не рассказывать. Просто откройте.",
    "С третьего этажа. Лифт не работает, я шёл в темноте на ощупь.",
    "С крыши. Хотел увидеть, что творится. Не стоило.",
    "Из соседней квартиры. Стены тонкие, я слышал, как вы ходите. Мне страшно." };
static const char* H2[] = {
    "Люди кричат внизу. Один смотрел на меня и улыбался. Не моргал. Я бежал.",
    "Дождь жжёт кожу. На площади люди падали и вставали — уже другими.",
    "Сирены умолкли. Слышно только, как что-то ходит по подъездам.",
    "Я видел, как у соседки изменилось лицо. Она тянулась ко мне и шептала моё имя.",
    "Всё горит на западе. Оттуда никто не возвращается." };
static const char* H3[] = {
    "(неловко улыбается) Вы серьёзно? Мне сейчас не до улыбок…",
    "(слабо улыбается и вытирает лицо) Ну… вот. Довольны?",
    "(нервно усмехается) Я так замёрз, что лицо не слушается." };
static const char* M0[] = {
    "Я человек. Меня зовут %s. Я человек. Откройте дверь.",
    "Здравствуйте. Меня зовут %s. Мне холодно. Откройте дверь. Откройте дверь.",
    "Я ваш сосед. Я всегда жил рядом с вами. Откройте, пожалуйста." };
static const char* M1[] = {
    "Оттуда. Оттуда, где тихо.", "Из дома. Из вашего дома. Откройте.",
    "С улицы. С улицы. С улицы.", "Сверху. Там больше никого. Теперь тихо." };
static const char* M2[] = {
    "Всё хорошо. Все люди хорошие. Вы тоже хороший человек. Откройте.",
    "Небо стало красивым. Нужно только впустить.",
    "Ничего не случилось. Я ничего не помню. Мне нужно внутрь." };
static const char* M3[] = {
    "Улыбка. Вот так? Вот так? Вот так?", "(замирает с широкой улыбкой и долго не моргает)",
    "(улыбка растягивается шире, чем должна)" };

template <size_t N> static std::string pick(const char* (&a)[N]) { return a[GetRandomValue(0, (int)N - 1)]; }

static Guest makeGuest(int day)
{
    Guest g;
    g.name = NAMES[GetRandomValue(0, 19)];
    float pm = 0.25f + 0.035f * day;
    g.mutant = frand() < pm;
    g.skin = GetRandomValue(0, 4); g.hair = GetRandomValue(0, 4); g.shirt = GetRandomValue(0, 4);
    g.tell = g.mutant ? 0.3f + 0.7f * frand() : 0.0f;
    float imitate = day >= 5 ? 0.5f : 0.12f;   // later mutants learn to talk like people
    for (int q = 0; q < 4; q++) {
        bool human = !g.mutant || frand() < imitate;
        std::string s;
        if (q == 0) s = human ? pick(H0) : pick(M0);
        if (q == 1) s = human ? pick(H1) : pick(M1);
        if (q == 2) s = human ? pick(H2) : pick(M2);
        if (q == 3) s = g.mutant ? pick(M3) : pick(H3);
        g.ans[q] = rep(s, "%s", g.name);
    }
    return g;
}

// ----------------------------------------------------------------------------
//  Game state
// ----------------------------------------------------------------------------
static State st = ST_MENU;
static int day = 1, sanity = MAX_SANITY;
static float gameMin = 8 * 60;
static Vector3 pos = { 0, 1.6f, 1.5f };
static float yaw = 0, pitch = 0, bob = 0;
static bool camUp = false;
static float fovCur = 65.0f, shotCd = 0, flashAmt = 0;
static std::vector<Guest> inside, waiting;
static std::vector<float> arrivals; static size_t nextArr = 0;
static std::vector<Anom> anoms;
static std::vector<Photo> photos;
static int reports = 0, followers = 0, totalPhotos = 0;
static float knockTimer = 0, knockGap = 0, doorShake = 0, spawnT = 40, scareT = 0, lightning = 0, nextLightning = 15, thunderDelay = -1;
static int knocksLeft = 0, lastSec = -1;
static bool firstAnomHint = false;
static std::string msg; static float msgT = 0;
static std::string reply; static bool cctv = false, nameKnown = false; static float smileT = 0, doorT = 0;
static int introIdx = 0; static float stepAcc = 0;
static float nightT = 0; static std::vector<std::string> nightLines; static bool nightDead = false; static std::string deadReason;
static int pcSel = 0; static std::string pcMsg;
static std::string overTitle, overText;

// ---- survival / street state ----
static int hp = 100, money = 150, rations = 4;
static bool gunUp = false, rainOn = true, nightWarned = false;
static Vector3 vel = { 0, 0, 0 }, dashDir = { 0, 0, 1 };
static float stam = 100, dashT = 0, dashCd = 0, hitMark = 0, hordeT = 20, groanT = 3, mouseSens = 1.0f, fovBase = 65.0f, masterVol = 1.0f;
static bool stamLock = false, invertY = false, questDone[13];
static State settingsFrom = ST_MENU;

// ---- online (multiplayer) ----
static bool online = false, mcOnlineWorld = false, mcFromNet = false, chatOpen = false;
static std::string oName = "Игрок", oHost = "127.0.0.1:7777", oAddr, oSrvName = "Мой сервер", oMsg, chatBuf;
static int listSel = 0;
static int oMode = 0, oField = 0;                 // oMode: 0 выбор, 1 подключиться, 2 создать сервер
static bool oHosting = false, oHostWait = false;  // сервер запущен внутри этой игры
static int menuSel = 0;
static bool metFriend = false; static int netBlocks = 0, chatSent = 0;   // для онлайн-квестов
// ключ "общего мира": игроки видят друг друга только если ключи совпадают (-1 = личная квартира)
static int netKey() { return (int)loc * 1000 + (loc == L_REALM ? realmIdx : 0); }   // каждый мир (и квартира, и лестница) — общий: игроки видят друг друга
static int lastHitBy = -1; static float lastHitT = 0, invulnT = 0;   // PvP: кто ударил последним, защита после возрождения
static int setRow = 0;
static float reloadT = 0, fireCd = 0, muzzle = 0, hurtT = 0, blackT = 0, recoil = 0, alarmT = 8, boomT = 25, stepT = 0;
static int stepSeq = 0;
struct Npc { float x, z, tx, tz, hp, atk, wander, face, deadT, hit; bool hostile, disguised, dead, aggro; int skin, hair, shirt, lineIdx; float sc; int kind; float spd; };
static std::vector<Npc> npcs;
struct Flake { float x, y, z; };
static Flake flakes[170];
static int promptAct = 0, promptIdx = -1; static std::string promptTxt;
static std::string shopMsg;
static Color skyCol = { 3, 4, 6, 255 };
static bool mcReady = false;
static bool hasKey = false, sawBomb = false, farmInit = false, sirenOn = false;
static int vegDone = 0, sheepDone = 0, cityPhase = 0;
static float cityT = 0, cityFlash = 0, chirpT = 5;
struct Plot { int state; float t; };
static Plot plots[6];
static const float PLOTX[6] = { 253.5f, 256.5f, 253.5f, 256.5f, 253.5f, 256.5f };
static const float PLOTZ[6] = { -3.6f, -3.6f, 0.0f, 0.0f, 3.6f, 3.6f };
struct Sheep { float x, z, tx, tz, wt; bool follow, penned; };
static Sheep sheep[5];
struct ShopItem { const char* name; int price; int kind; int val; };
static const ShopItem SHOP[7] = { { "Консервы (+2 запаса)", 18, 0, 2 }, { "Хлеб (+1 запас)", 8, 0, 1 }, { "Вода (+1 запас)", 6, 0, 1 }, { "Патроны для дробовика, 4 шт.", 20, 1, 4 }, { "Аптечка (+50 здоровья)", 30, 2, 50 }, { "Пистолет", 60, 3, 0 }, { "Патроны 9 мм, 24 шт.", 25, 5, 24 } };
static int priceOf(int base) { return base + base * (day - 1) / 10; }


static void notify(const std::string& s, float t = 4.0f) { msg = s; msgT = t; }

static Vector3 fwdVec() { return Vector3{ cosf(pitch) * sinf(yaw), sinf(pitch), -cosf(pitch) * cosf(yaw) }; }

static void startDay()
{
    gameMin = 8 * 60;
    anoms.clear(); waiting.clear();
    arrivals.clear(); nextArr = 0;
    int n = GetRandomValue(1, 3);
    float t = 9.0f * 60 + frand() * 60;
    for (int i = 0; i < n; i++) { arrivals.push_back(t); t += 120 + frand() * 140; }
    spawnT = 25 + frand() * 25; knockTimer = 0; knocksLeft = 0; scareT = 0; nightWarned = false;
    notify(TextFormat("ДЕНЬ %d. Ждите стук. К ночи в квартире должно быть минимум %d живых людей.", day, needGuests(day)), 8.0f);
}

static void resetGame()
{
    mcReady = false; hasKey = false; sawBomb = false; farmInit = false; vegDone = 0; sheepDone = 0; cityPhase = 0; cityT = 0; cityFlash = 0; sirenOn = false;
    for (auto& pl : plots) { pl.state = 0; pl.t = 0; }
    hp = 100; money = 150; rations = 4; initWeapons(); initPicks(); gunUp = false; loc = L_FLAT; realmIdx = 0; realmMax = -1; kills = 0; totalKills = 0; stam = 100; vel = Vector3{ 0, 0, 0 };
    for (int q = 0; q < 13; q++) questDone[q] = false;
    metFriend = false; netBlocks = 0; chatSent = 0;
    loc = L_FLAT; floorNo = 7; npcs.clear(); blackT = 0; hurtT = 0; reloadT = 0;
    day = 1; sanity = MAX_SANITY; inside.clear(); photos.clear(); reports = 0; followers = 0; totalPhotos = 0;
    pos = Vector3{ 0, 1.6f, 1.5f }; yaw = 0; pitch = 0; camUp = false; firstAnomHint = false;
    lightning = 0; nextLightning = 12 + frand() * 15;
    startDay();
}

// ----------------------------------------------------------------------------
//  Night resolution
// ----------------------------------------------------------------------------
static void startNight()
{
    st = ST_NIGHT; nightT = 0; nightLines.clear(); nightDead = false; deadReason.clear();
    waiting.clear(); camUp = false; fovCur = 65;
    nightLines.push_back("Вы ложитесь спать. Дождь стучит по стеклу.");
    nightLines.push_back("Часы на кухне тикают. Тик. Тик. Тик.");
    nightLines.push_back("В дверь ломятся. Удар. Ещё удар. Металл гнётся.");

    // 1) hidden mutants kill real people
    std::vector<int> mut;
    for (size_t i = 0; i < inside.size(); i++) if (inside[i].mutant && inside[i].alive) mut.push_back((int)i);
    std::string killedNames;
    for (size_t k = 0; k < mut.size(); k++) {
        std::vector<int> hum;
        for (size_t i = 0; i < inside.size(); i++) if (!inside[i].mutant && inside[i].alive) hum.push_back((int)i);
        if (hum.empty()) {
            nightDead = true;
            deadReason = "Вы впустили мутанта. Среди живых не осталось людей, кроме вас. Ночью он пришёл за вами.";
            nightLines.push_back("С кухни слышны шаги. Они медленно приближаются к спальне…");
            break;
        }
        int v = hum[GetRandomValue(0, (int)hum.size() - 1)];
        inside[v].alive = false;
        killedNames += (killedNames.empty() ? "" : ", ") + inside[v].name;
        nightLines.push_back("Из кухни доносится приглушённый вскрик. Потом — тишина.");
    }
    // 2) monsters vs door
    if (!nightDead) {
        int humans = 0;
        for (auto& g : inside) if (g.alive && !g.mutant) humans++;
        if (humans < needGuests(day)) {
            nightDead = true;
            deadReason = "Монстры выломали дверь. В квартире было слишком мало людей, чтобы удержать её.";
            nightLines.push_back("Дверь не выдерживает. Петли вылетают из стены…");
        } else {
            nightLines.push_back("Дверь выдержала. Люди в квартире держали её до рассвета.");
            if (!killedNames.empty()) nightLines.push_back("Утром вы находите тело: " + killedNames + ".");
            hp = std::min(100, hp + 20);
            std::vector<int> hum2;
            for (size_t i = 0; i < inside.size(); i++) if (!inside[i].mutant && inside[i].alive) hum2.push_back((int)i);
            int people = (int)hum2.size() + 1;
            if (rations >= people) { rations -= people; nightLines.push_back("За ужином съедено запасов: " + std::to_string(people) + "."); }
            else {
                int shortage = people - rations; rations = 0;
                int leave = std::min(shortage, (int)hum2.size());
                std::string lv;
                for (int k = 0; k < leave; k++) {
                    std::vector<int> h;
                    for (size_t i = 0; i < inside.size(); i++) if (!inside[i].mutant && inside[i].alive) h.push_back((int)i);
                    int v = h[GetRandomValue(0, (int)h.size() - 1)];
                    inside[v].alive = false; lv += (lv.empty() ? "" : ", ") + inside[v].name;
                }
                if (leave > 0) nightLines.push_back("Еды не хватило. Ночью ушли искать пропитание: " + lv + ".");
                int starve = shortage - leave;
                if (starve > 0) {
                    hp -= 25 * starve; nightLines.push_back("Вы легли спать голодным. Силы на исходе.");
                    if (hp <= 0) { nightDead = true; deadReason = "Вы умерли от голода. Нужно было выходить в магазин."; }
                }
            }
            nightLines.push_back("Наступает утро.");
        }
    }
    // remove the dead from the list
    inside.erase(std::remove_if(inside.begin(), inside.end(), [](const Guest& g) { return !g.alive; }), inside.end());
    PlaySound(sThump);
}

static void finishNight()
{
    if (nightDead) {
        st = ST_OVER; overTitle = "ВЫ ПОГИБЛИ"; overText = deadReason;
        EnableCursor();
        return;
    }
    if (day >= TOTAL_DAYS) { st = ST_END; EnableCursor(); return; }
    day++;
    sanity = std::min(MAX_SANITY, sanity + 1);
    pos = Vector3{ -2.9f, 1.6f, 0.6f }; yaw = 1.57f; pitch = 0;
    startDay();
    st = ST_PLAY;
}

// ----------------------------------------------------------------------------
//  Anomalies
// ----------------------------------------------------------------------------
static const float SH_SPOT[4][2] = { { 0.0f, 1.9f }, { 4.6f, -1.5f }, { -4.4f, -0.7f }, { -3.0f, -3.2f } };
static const float HAND_SPOT[4][3] = { { -1.13f, -1.2f, 0 }, { 3.2f, -1.065f, 1 }, { -4.93f, 0.4f, 0 }, { -3.31f, -3.0f, 0 } };

static int flatAnoms() { int c = 0; for (auto& a : anoms) if (a.room < 4) c++; return c; }

static void spawnAnomaly()
{
    int pr = roomOf(pos.x, pos.z);
    int room;
    int tries = 0;
    do { room = GetRandomValue(0, 3); tries++; } while ((room == pr || [&] { for (auto& a : anoms) if (a.room == room) return true; return false; }()) && tries < 20);
    Anom a; a.room = room; a.orient = 0; a.x = a.z = 0;
    a.life = day >= 6 ? 55.0f : 75.0f;
    int t = GetRandomValue(0, room == R_KIT ? 2 : 1);
    a.type = t;
    if (t == A_SHADOW) { a.x = SH_SPOT[room][0]; a.z = SH_SPOT[room][1]; }
    else if (t == A_HAND) { a.x = HAND_SPOT[room][0]; a.z = HAND_SPOT[room][1]; a.orient = (int)HAND_SPOT[room][2]; }
    else { a.x = 4.6f; a.z = -4.6f; }
    anoms.push_back(a);
    PlaySound(sWhisper);
    if (!firstAnomHint) { firstAnomHint = true; notify("Свет мерцает в одной из комнат… Что-то не так. Достаньте камеру [F] и сделайте снимок [ЛКМ].", 8.0f); }
}

static Vector3 anomCenter(const Anom& a)
{
    if (a.type == A_SHADOW) return Vector3{ a.x, 1.0f, a.z };
    if (a.type == A_HAND) return Vector3{ a.x, 1.3f, a.z };
    if (a.type == A_CAR) return Vector3{ a.x, 1.0f, a.z };
    return Vector3{ 4.6f, 0.9f, -4.4f };
}

static void takePhoto()
{
    shotCd = 1.4f; flashAmt = 1.0f; PlaySound(sShutter);
    int pr = roomOf(pos.x, pos.z);
    Vector3 f = fwdVec();
    for (size_t i = 0; i < anoms.size(); i++) {
        Anom& a = anoms[i];
        if (a.room != pr) continue;
        Vector3 c = anomCenter(a);
        Vector3 d = Vector3Subtract(c, pos);
        float dist = Vector3Length(d);
        if (dist > (pr == 4 ? 24.0f : 9.0f)) continue;
        if (Vector3DotProduct(Vector3Normalize(d), f) > 0.94f) {
            photos.push_back(Photo{ a.type, day }); totalPhotos++;
            notify(std::string("Снимок сделан: ") + ANAME[a.type] + ". Аномалия исчезла. Снимок можно опубликовать в блоге.", 5.0f);
            anoms.erase(anoms.begin() + i);
            return;
        }
    }
}

static void gameOver(const std::string& title, const std::string& text)
{
    st = ST_OVER; overTitle = title; overText = text; EnableCursor();
}

static void teleport(Loc l, float x, float z, float yw)
{
    loc = l; pos.x = x; pos.z = z; pos.y = 1.6f; yaw = yw; pitch = 0; blackT = 1.0f; camUp = false; vel = Vector3{ 0, 0, 0 }; dashT = 0;
}

static void spawnStreet()
{
    npcs.clear();
    anoms.erase(std::remove_if(anoms.begin(), anoms.end(), [](const Anom& a) { return a.room == 4; }), anoms.end());
    auto place = [&](float& x, float& z) {
        for (int k = 0; k < 60; k++) {
            x = 48 + frand() * 38; z = -17 + frand() * 34;
            if (walkStreet(x, z) && Vector2Distance(Vector2{ x, z }, Vector2{ 42, 0 }) > 12) return;
        }
        x = 60; z = 0;
    };
    for (int i = 0; i < 6; i++) {
        Npc n = {}; place(n.x, n.z); n.tx = n.x; n.tz = n.z; n.hp = 40;
        n.disguised = frand() < 0.3f; n.skin = GetRandomValue(0, 4); n.hair = GetRandomValue(0, 4); n.shirt = GetRandomValue(0, 4);
        n.lineIdx = GetRandomValue(0, 7); n.face = frand() * 6.28f;
        npcs.push_back(n);
    }
    int nm = 3 + day / 3;
    for (int i = 0; i < nm; i++) {
        Npc n = {}; place(n.x, n.z); n.tx = n.x; n.tz = n.z; n.hp = 70.0f + day * 3; n.hostile = true;
        n.skin = GetRandomValue(0, 4); n.hair = GetRandomValue(0, 4); n.shirt = GetRandomValue(0, 4); n.face = frand() * 6.28f;
        npcs.push_back(n);
    }
    // street anomalies
    const float SS[5][2] = { { 58, 8 }, { 70, -5 }, { 50, -9 }, { 82, 10 }, { 62, -12 } };
    const float HS[3] = { 55, 62, 86 };
    const float CS[3][2] = { { 62, 15.5f }, { 78, -15 }, { 50, 16 } };
    int types[3] = { 0, 1, 2 };
    for (int k = 2; k > 0; k--) std::swap(types[k], types[GetRandomValue(0, k)]);
    for (int i = 0; i < 2; i++) {
        Anom a; a.room = 4; a.life = 1e9f; a.orient = 0; a.type = types[i] == 0 ? A_SHADOW : (types[i] == 1 ? A_HAND : A_CAR);
        if (a.type == A_SHADOW) { int k = GetRandomValue(0, 4); a.x = SS[k][0]; a.z = SS[k][1]; }
        else if (a.type == A_HAND) { a.x = HS[GetRandomValue(0, 2)]; a.z = -19.93f; a.orient = 1; }
        else { int k = GetRandomValue(0, 2); a.x = CS[k][0]; a.z = CS[k][1]; }
        anoms.push_back(a);
    }
    for (auto& f : flakes) { f.x = pos.x + (frand() - 0.5f) * 28; f.y = frand() * 8; f.z = pos.z + (frand() - 0.5f) * 28; }
    alarmT = 4 + frand() * 5; boomT = 15 + frand() * 15;
}

static void lootDrop(int bonus)
{
    if (frand() < 0.30f + 0.2f * bonus) {
        std::vector<int> own; for (int i = 0; i < 7; i++) if (hasW[i]) own.push_back(i);
        if (!own.empty()) { int w = own[GetRandomValue(0, (int)own.size() - 1)]; const Weapon& wp = WEAPONS[w]; int a = std::max(2, wp.mag / 2); ammoRes[wp.ammoType] += a; notify(std::string("+ патроны: ") + wp.name, 1.5f); }
    } else if (frand() < 0.08f && hp < 100) { hp = std::min(100, hp + 12); notify("+ немного здоровья", 1.5f); }
}

static void damageNpc(Npc& n, float dmg)
{
    n.hp -= dmg; n.hit = 0.2f; hitMark = 0.15f;
    if (n.disguised) { n.disguised = false; n.hostile = true; }
    if (n.kind >= 2) n.aggro = true;
    if (n.hp <= 0 && !n.dead) {
        n.dead = true; n.deadT = 0;
        if (n.hostile) {
            kills++; totalKills++;
            if (n.kind >= 2) { money += GetRandomValue(1, 4); lootDrop(n.kind == 4 ? 2 : 0); }
            else {
                int m = (n.kind == 1 ? 40 : 4 + GetRandomValue(0, 8)) + day; money += m; PlaySound(sCoin);
                std::string t = "Враг убит. Найдено денег: " + std::to_string(m) + " руб.";
                if (n.kind == 1 || frand() < 0.3f) { ammoRes[WEAPONS[curW].ammoType] += 2; t += " + патроны."; }
                notify(t, 3.0f);
            }
        } else {
            sanity--; scareT = 1.0f; PlaySound(sScare);
            notify("Вы убили живого человека… Руки дрожат. Рассудок падает.", 4.0f);
            if (sanity <= 0) gameOver("РАССУДОК ПОТЕРЯН", "Вы застрелили невиновного. Это воспоминание сожрало вас изнутри.");
        }
    }
}

// Луч против других игроков (голова / торс / ноги). Возвращает id игрока или -1.
static int pvpHitScan(Vector3 o, Vector3 d, float range, float* ttOut, bool* head)
{
    int best = -1; float bt = 1e9f; bool bh = false; int mk = netKey();
    if (!online || net::status() != net::ONLINE) return -1;
    static const float OFF[3] = { 0.06f, -0.47f, -1.22f }, RAD[3] = { 0.30f, 0.45f, 0.34f };
    for (auto& p : net::players()) {
        if (p.key != mk) continue;
        for (int k = 0; k < 3; k++) {
            Vector3 v = { p.x - o.x, p.y + OFF[k] - o.y, p.z - o.z };
            float tt = Vector3DotProduct(v, d);
            if (tt < 0.3f || tt > range || tt >= bt) continue;
            if (Vector3Length(Vector3Subtract(v, Vector3Scale(d, tt))) < RAD[k]) { bt = tt; best = p.id; bh = (k == 0); }
        }
    }
    if (best >= 0) { if (ttOut) *ttOut = bt; if (head) *head = bh; }
    return best;
}

static void mcGunPellet(Vector3 d, const Weapon& w);
static void fireWeapon()
{
    const Weapon& w = WEAPONS[curW];
    magW[curW]--; fireCd = w.rate; muzzle = 0.09f; recoil = fminf(1.0f, 0.4f + w.dmg * w.pellets * 0.004f);
    SetSoundPitch(sShot, w.snd); SetSoundVolume(sShot, w.vol); PlaySound(sShot);
    pitch += w.kick; yaw += (frand() - 0.5f) * w.kick * 0.6f;
    Vector3 f = fwdVec(), up = { 0, 1, 0 };
    Vector3 r = Vector3Normalize(Vector3CrossProduct(f, up));
    Vector3 u = Vector3CrossProduct(r, f);
    std::map<int, float> pvpDmg;   // урон по игрокам за этот выстрел (дробь — суммой)
    for (int p = 0; p < w.pellets; p++) {
        Vector3 d = Vector3Normalize(Vector3Add(f, Vector3Add(Vector3Scale(r, (frand() - 0.5f) * w.spread * 2), Vector3Scale(u, (frand() - 0.5f) * w.spread * 2))));
        { float ptt = 0; bool hd = false; int pid = pvpHitScan(pos, d, w.range, &ptt, &hd);
          if (pid >= 0) { pvpDmg[pid] += w.dmg * Clamp(1.3f - ptt / w.range, 0.25f, 1.0f) * 0.7f * (hd ? 1.5f : 1.0f); hitMark = 0.15f; continue; } }
        if (loc == L_MC) { mcGunPellet(d, w); continue; }
        std::vector<std::pair<float, int>> hits;
        for (size_t i = 0; i < npcs.size(); i++) {
            Npc& n = npcs[i]; if (n.dead) continue;
            float scl = n.sc > 0 ? n.sc : 1.0f;
            Vector3 v = { n.x - pos.x, 1.1f * scl - pos.y, n.z - pos.z };
            float tt = Vector3DotProduct(v, d);
            if (tt < 0.3f || tt > w.range) continue;
            Vector3 perp = Vector3Subtract(v, Vector3Scale(d, tt));
            if (Vector3Length(perp) < 0.55f * scl) hits.push_back({ tt, (int)i });
        }
        if (hits.empty()) continue;
        std::sort(hits.begin(), hits.end());
        int maxh = w.pierce ? 4 : 1;
        for (int k = 0; k < (int)hits.size() && k < maxh; k++) damageNpc(npcs[hits[k].second], w.dmg * Clamp(1.3f - hits[k].first / w.range, 0.25f, 1.0f) * powf(0.75f, (float)k));
    }
    for (auto& pd : pvpDmg) net::sendHit(pd.first, (int)(pd.second + 0.5f));
    for (auto& n : npcs) if (n.hostile && !n.dead && Vector2Distance(Vector2{ n.x, n.z }, Vector2{ pos.x, pos.z }) < 45.0f) n.aggro = true;
}

static const char* CIV_LINES[8] = {
    "Не ходите к площади. Там что-то стоит и смотрит.",
    "В магазине ещё есть тушёнка. Торопитесь, цены растут каждый день.",
    "Видели свет в окнах семнадцатого? Там давно никто не живёт.",
    "Не доверяйте тем, кто улыбается слишком широко.",
    "Ночью по подъездам ходят и стучат. Не открывайте тем, кто молчит.",
    "Снег чёрный. Не ешьте его.",
    "Дробовик — это хорошо. Но патроны быстро кончаются.",
    "Если услышите гудок машины ночью — не выходите." };

static void updateNpcs(float dt)
{
    for (auto& n : npcs) {
        if (n.dead) { n.deadT += dt; continue; }
        n.hit = fmaxf(0, n.hit - dt); n.atk = fmaxf(0, n.atk - dt);
        float dx = pos.x - n.x, dz = pos.z - n.z; float d = sqrtf(dx * dx + dz * dz);
        if (n.disguised && d < 6.5f) {
            n.disguised = false; n.hostile = true; n.hp = 60; scareT = 0.5f; PlaySound(sScare);
            notify("Он улыбается слишком широко… Это мутант!", 3.0f);
        }
        float scl = n.sc > 0 ? n.sc : 1.0f;
        if (n.kind == 1 && d < 45.0f) { n.deadT += 0; static float stomp = 0; stomp -= dt * 0.1f; if (stomp <= 0) { stomp = 1.0f; SetSoundVolume(sThump, Clamp(1.1f - d / 40.0f, 0.1f, 0.8f)); PlaySound(sThump); } }
        if (n.hostile && (d < (n.kind == 1 ? 22.0f : (n.kind >= 2 ? 30.0f : 16.0f)) || n.aggro)) {
            float sp = n.kind == 1 ? 2.1f : 2.0f + 0.06f * day;
            if (n.kind >= 2) sp = n.spd;
            if (d > 1.0f * scl) {
                float nx = n.x + dx / d * sp * dt, nz2 = n.z + dz / d * sp * dt;
                if (n.kind == 1 || walkable(nx, n.z)) n.x = nx;
                if (n.kind == 1 || walkable(n.x, nz2)) n.z = nz2;
            }
            n.face = atan2f(dx, dz);
            if (d < 1.25f * scl && n.atk <= 0) { hp -= (n.kind == 1 ? 28 : (n.kind == 2 ? 8 : (n.kind == 3 ? 6 : (n.kind == 4 ? 22 : 12 + day)))); hurtT = 0.45f; PlaySound(sHurt); n.atk = n.kind == 1 ? 1.8f : (n.kind == 3 ? 0.8f : (n.kind == 4 ? 1.4f : 1.0f)); }
        } else {
            n.wander -= dt;
            if (n.wander <= 0) { n.tx = n.x + (frand() - 0.5f) * 14; n.tz = n.z + (frand() - 0.5f) * 14; n.wander = 3 + frand() * 5; }
            float tx = n.tx - n.x, tz = n.tz - n.z, td = sqrtf(tx * tx + tz * tz);
            if (td > 0.3f) {
                float sp = n.hostile ? 0.5f : 0.75f;
                float nx = n.x + tx / td * sp * dt, nz2 = n.z + tz / td * sp * dt;
                if (n.kind == 1 || walkable(nx, n.z)) n.x = nx; else n.wander = 0;
                if (n.kind == 1 || walkable(n.x, nz2)) n.z = nz2; else n.wander = 0;
                n.face = atan2f(tx, tz);
            }
        }
    }
    npcs.erase(std::remove_if(npcs.begin(), npcs.end(), [](const Npc& n) { return n.dead && n.deadT > 25.0f; }), npcs.end());
}

static void updateSnow(float dt, float fall = 1.3f, float drift = 0.9f)
{
    for (auto& f : flakes) {
        f.y -= dt * fall; f.x += dt * drift; f.z += dt * drift * 0.3f;
        if (f.y < 0) f.y = 8;
        if (f.x > pos.x + 14) f.x -= 28;
        else if (f.x < pos.x - 14) f.x += 28;
        if (f.z > pos.z + 14) f.z -= 28;
        else if (f.z < pos.z - 14) f.z += 28;
    }
}


static void spawnForest()
{
    npcs.clear();
    const float G[4][2] = { { 360, 14 }, { 380, -18 }, { 400, 12 }, { 412, -10 } };
    for (int i = 0; i < 4; i++) {
        Npc n = {}; n.x = G[i][0]; n.z = G[i][1]; n.tx = n.x; n.tz = n.z; n.hp = 380; n.hostile = true; n.kind = 1; n.sc = 3.4f;
        n.skin = 3; n.hair = 4; n.shirt = i % 5; n.face = frand() * 6.28f; npcs.push_back(n);
    }
}
static void spawnMaze()
{
    npcs.clear();
    for (int i = 0; i < 3; i++) {
        Npc n = {}; for (int k = 0; k < 80; k++) { n.x = 430 + frand() * 34; n.z = -20 + frand() * 40; if (walkable(n.x, n.z)) break; }
        n.tx = n.x; n.tz = n.z; n.hp = 70; n.hostile = true; n.skin = GetRandomValue(0, 4); n.hair = GetRandomValue(0, 4); n.shirt = GetRandomValue(0, 4); n.sc = 1.0f;
        npcs.push_back(n);
    }
}
static void spawnCity()
{
    npcs.clear(); anoms.erase(std::remove_if(anoms.begin(), anoms.end(), [](const Anom& a) { return a.room == 4; }), anoms.end());
    for (int i = 0; i < 12; i++) {
        Npc n = {}; for (int k = 0; k < 80; k++) { n.x = 46 + frand() * 40; n.z = -17 + frand() * 34; if (walkStreet(n.x, n.z) && Vector2Distance(Vector2{ n.x, n.z }, Vector2{ 60, -1.5f }) > 4) break; }
        n.tx = n.x; n.tz = n.z; n.hp = 40; n.skin = GetRandomValue(0, 4); n.hair = GetRandomValue(0, 4); n.shirt = GetRandomValue(0, 4); n.lineIdx = GetRandomValue(0, 5); n.face = frand() * 6.28f; n.sc = 1.0f;
        npcs.push_back(n);
    }
    cityT = 0; cityPhase = 0; cityFlash = 0; sirenOn = false;
    for (auto& f : flakes) { f.x = pos.x + (frand() - 0.5f) * 28; f.y = frand() * 8; f.z = pos.z + (frand() - 0.5f) * 28; }
}
static void initFarm()
{
    farmInit = true;
    for (int i = 0; i < 5; i++) {
        Sheep& sh = sheep[i]; sh = Sheep{};
        for (int k = 0; k < 60; k++) { sh.x = 210 + frand() * 80; sh.z = -45 + frand() * 90; if (fabsf(sh.x - 250) > 24 || fabsf(sh.z) > 24) { if (sh.z < 21 || sh.z > 33 || sh.x < 234 || sh.x > 250) break; } }
        sh.tx = sh.x; sh.tz = sh.z;
    }
}
static void updateFarm(float dt)
{
    for (auto& pl : plots) if (pl.state == 1) { pl.t -= dt; if (pl.t <= 0) pl.state = 2; }
    for (int i = 0; i < 5; i++) {
        Sheep& sh = sheep[i];
        sh.wt -= dt;
        if (sh.penned) {
            if (sh.wt <= 0) { sh.tx = 237 + frand() * 10; sh.tz = 23 + frand() * 8; sh.wt = 3 + frand() * 4; }
        } else if (sh.follow) {
            float dx = pos.x - sh.x, dz = pos.z - sh.z, d = sqrtf(dx * dx + dz * dz);
            if (d > 2.3f) { sh.x += dx / d * 2.5f * dt; sh.z += dz / d * 2.5f * dt; }
            if (sh.x > 236.6f && sh.x < 247.4f && sh.z > 22.6f && sh.z < 31.4f) {
                sh.penned = true; sh.follow = false; sheepDone++; sh.tx = sh.x; sh.tz = sh.z; PlaySound(sBleat);
                notify(std::string("Овца в загоне! ") + std::to_string(sheepDone) + "/5", 3.0f);
            }
            continue;
        } else if (sh.wt <= 0) {
            sh.tx = Clamp(sh.x + (frand() - 0.5f) * 10, 195.0f, 305.0f); sh.tz = Clamp(sh.z + (frand() - 0.5f) * 10, -65.0f, 65.0f); sh.wt = 3 + frand() * 5;
            if (frand() < 0.25f) { SetSoundVolume(sBleat, Clamp(1.0f - Vector2Distance(Vector2{ pos.x, pos.z }, Vector2{ sh.x, sh.z }) / 40.0f, 0.0f, 0.6f)); PlaySound(sBleat); }
        }
        float tx = sh.tx - sh.x, tz = sh.tz - sh.z, td = sqrtf(tx * tx + tz * tz);
        if (td > 0.3f) { sh.x += tx / td * 0.5f * dt; sh.z += tz / td * 0.5f * dt; }
    }
    if (sheepDone >= 5 && vegDone >= 4 && !hasKey) { hasKey = true; notify("Работа на ферме выполнена! Ключ от подвала лежит на столе в доме.", 7.0f); PlaySound(sCoin); }
    chirpT -= dt;
    if (chirpT <= 0) { chirpT = 4 + frand() * 8; SetSoundVolume(sChirp, 0.5f); PlaySound(sChirp); }
}



// ===========================================================================
//  CUBE WORLD (Minecraft-like): terrain, mining, building, crafting, mobs
// ===========================================================================
static void giveWeapon(int id, bool announce);
static const int MW = 128, MH = 64, MD = 128;
static unsigned char MCB[MW * MH * MD];
enum { B_AIR = 0, B_GRASS, B_DIRT, B_STONE, B_COBBLE, B_LOG, B_PLANKS, B_LEAVES, B_SAND, B_GLASS, B_COAL, B_IRON, B_DIAM, B_BEDROCK, B_TABLE, B_FURNACE, B_CHEST, B_TORCH, B_FARM, B_WHEAT0, B_WHEAT1, B_WHEAT2, B_WHEAT3, B_BED, B_FLOWER, B_PORTAL, B_COUNT };
enum { I_STICK = 100, I_COAL, I_IRONORE, I_INGOT, I_DIAMOND, I_RAW, I_COOKED, I_WHEAT, I_SEEDS, I_BREAD, I_APPLE, I_WOOL, I_ARROW, I_BOW, I_TOOL = 110 };
static const int CX0 = 64, CZ0 = 64, SPAWN_Y = 26;
struct Stack { int id, n; };
struct Chest { int x, y, z; Stack s[27]; };
struct McMob { float x, y, z, vx, vy, vz; int type; float hp, atk, wt, tx, tz, face, hurt; bool ground; };
struct Sp { int x, y, z; };
static Stack inv[36], cursorStack = { 0, 0 };
static std::vector<Chest> chests;
static std::vector<McMob> mobs;
static std::vector<Sp> specials;
static unsigned mcSeed = 1234u;
static float mcT = 0.08f, mcFood = 100, mcVy = 0, mineT = 0, atkCd = 0, bowCd = 0, cropT = 0, spawnT2 = 0, saveT = 0, fallV = 0;
static bool mcGround = false;
static int sel = 0, mcUiMode = 0, mcChest = -1, recScroll = 0;
static int tgtX = 0, tgtY = 0, tgtZ = 0, tgtFX = 0, tgtFY = 0, tgtFZ = 0, mineX = -1, mineY = -1, mineZ = -1;
static bool tgtHit = false;
static Mesh chunkMesh[8][8]; static bool chunkLoaded[8][8], chunkDirty[8][8];
static Material mcMat;
static Color bTop[B_COUNT], bSide[B_COUNT], bBot[B_COUNT]; static int bMat[B_COUNT];

static inline bool isSpecial(int b) { return b == B_TORCH || (b >= B_WHEAT0 && b <= B_WHEAT3) || b == B_BED || b == B_FLOWER; }
static inline bool isCube(int b) { return b != B_AIR && !isSpecial(b); }
static inline int mcIdx(int x, int y, int z) { return (y * MD + z) * MW + x; }
static int mcGet(int x, int y, int z) { if (y < 0) return B_BEDROCK; if (y >= MH) return B_AIR; if (x < 0 || z < 0 || x >= MW || z >= MD) return B_BEDROCK; return MCB[mcIdx(x, y, z)]; }

static float mh(int x, int y, int z) { unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)z * 2147483647u + mcSeed * 2654435761u; h = (h ^ (h >> 13)) * 1274126177u; h ^= h >> 16; return (h & 0xFFFFFF) / 16777215.0f; }
static float vn2(float x, float z) { int xi = (int)floorf(x), zi = (int)floorf(z); float fx = x - xi, fz = z - zi; fx = fx * fx * (3 - 2 * fx); fz = fz * fz * (3 - 2 * fz); return Lerp(Lerp(mh(xi, 0, zi), mh(xi + 1, 0, zi), fx), Lerp(mh(xi, 0, zi + 1), mh(xi + 1, 0, zi + 1), fx), fz); }
static float vn3(float x, float y, float z) {
    int xi = (int)floorf(x), yi = (int)floorf(y), zi = (int)floorf(z); float fx = x - xi, fy = y - yi, fz = z - zi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy); fz = fz * fz * (3 - 2 * fz);
    float a = Lerp(Lerp(mh(xi, yi, zi), mh(xi + 1, yi, zi), fx), Lerp(mh(xi, yi + 1, zi), mh(xi + 1, yi + 1, zi), fx), fy);
    float b = Lerp(Lerp(mh(xi, yi, zi + 1), mh(xi + 1, yi, zi + 1), fx), Lerp(mh(xi, yi + 1, zi + 1), mh(xi + 1, yi + 1, zi + 1), fx), fy);
    return Lerp(a, b, fz);
}
static float fbm2(float x, float z) { return vn2(x, z) * 0.6f + vn2(x * 2, z * 2) * 0.3f + vn2(x * 4, z * 4) * 0.1f; }
static int mcSurface(int x, int z) { for (int y = MH - 1; y > 0; y--) if (isCube(mcGet(x, y, z))) return y; return 1; }

static void initBlocks()
{
    auto S = [&](int b, Color t, Color sd, Color bo, int m) { bTop[b] = t; bSide[b] = sd; bBot[b] = bo; bMat[b] = m; };
    Color dirt = Col(132, 95, 65);
    S(B_GRASS, Col(96, 165, 62), dirt, dirt, M_GRASS); S(B_DIRT, dirt, dirt, dirt, M_DIRT);
    S(B_STONE, Col(128, 128, 134), Col(120, 120, 126), Col(110, 110, 116), M_PLAIN); S(B_COBBLE, Col(112, 112, 116), Col(105, 105, 110), Col(95, 95, 100), M_STONE);
    S(B_LOG, Col(155, 120, 72), Col(104, 76, 46), Col(155, 120, 72), M_WOOD); S(B_PLANKS, Col(176, 138, 84), Col(168, 130, 78), Col(160, 122, 72), M_WOOD);
    S(B_LEAVES, Col(60, 135, 46), Col(54, 124, 42), Col(50, 115, 40), M_HEDGE); S(B_SAND, Col(226, 212, 152), Col(218, 204, 146), Col(210, 196, 140), M_PLAIN);
    S(B_GLASS, Col(190, 228, 240), Col(180, 220, 235), Col(170, 210, 228), M_PLAIN);
    S(B_COAL, Col(40, 40, 46), Col(48, 48, 54), Col(44, 44, 50), M_PLAIN); S(B_IRON, Col(214, 160, 120), Col(204, 152, 112), Col(196, 146, 108), M_PLAIN);
    S(B_DIAM, Col(70, 235, 240), Col(64, 220, 228), Col(60, 210, 218), M_PLAIN); S(B_BEDROCK, Col(38, 38, 44), Col(34, 34, 40), Col(30, 30, 36), M_PLAIN);
    S(B_TABLE, Col(196, 150, 90), Col(150, 100, 50), Col(120, 80, 40), M_WOOD); S(B_FURNACE, Col(118, 118, 124), Col(96, 96, 102), Col(90, 90, 96), M_STONE);
    S(B_CHEST, Col(176, 120, 48), Col(150, 100, 40), Col(120, 80, 35), M_WOOD); S(B_FARM, Col(86, 58, 36), Col(110, 78, 52), Col(110, 78, 52), M_DIRT);
    S(B_PORTAL, Col(180, 80, 255), Col(180, 80, 255), Col(180, 80, 255), M_EMIT);
}

static std::string itemName(int id)
{
    static const char* BN[B_COUNT] = { "", "Трава", "Земля", "Камень", "Булыжник", "Бревно", "Доски", "Листва", "Песок", "Стекло", "Угольная руда", "Железная руда", "Алмазная руда", "Бедрок", "Верстак", "Печь", "Сундук", "Факел", "Грядка", "Росток", "Росток", "Пшеница", "Пшеница", "Кровать", "Цветок", "Портал" };
    if (id > 0 && id < B_COUNT) return BN[id];
    switch (id) {
    case I_STICK: return "Палка"; case I_COAL: return "Уголь"; case I_IRONORE: return "Железная руда (добытая)"; case I_INGOT: return "Железный слиток"; case I_DIAMOND: return "Алмаз";
    case I_RAW: return "Сырое мясо"; case I_COOKED: return "Жареное мясо"; case I_WHEAT: return "Пшеница"; case I_SEEDS: return "Семена"; case I_BREAD: return "Хлеб";
    case I_APPLE: return "Яблоко"; case I_WOOL: return "Шерсть"; case I_ARROW: return "Стрела"; case I_BOW: return "Лук";
    }
    if (id >= I_TOOL && id < I_TOOL + 20) {
        int k = id - I_TOOL, ty = k / 4, ti = k % 4;
        static const char* AF[4] = { "Деревянная", "Каменная", "Железная", "Алмазная" }; static const char* AM[4] = { "Деревянный", "Каменный", "Железный", "Алмазный" };
        static const char* NN[5] = { "кирка", "топор", "лопата", "меч", "мотыга" };
        bool m = (ty == 1 || ty == 3);
        return std::string(m ? AM[ti] : AF[ti]) + " " + NN[ty];
    }
    return "?";
}
static Color itemColor(int id)
{
    if (id > 0 && id < B_COUNT) return bTop[id].a == 0 && id == B_TORCH ? Col(255, 190, 70) : (id == B_TORCH ? Col(255, 190, 70) : (id == B_BED ? Col(200, 50, 50) : (id == B_FLOWER ? Col(240, 90, 120) : (id >= B_WHEAT0 && id <= B_WHEAT3 ? Col(210, 190, 70) : bTop[id]))));
    switch (id) {
    case I_STICK: return Col(150, 110, 60); case I_COAL: return Col(30, 30, 34); case I_IRONORE: return Col(214, 160, 120); case I_INGOT: return Col(220, 220, 226); case I_DIAMOND: return Col(80, 240, 245);
    case I_RAW: return Col(230, 130, 140); case I_COOKED: return Col(160, 95, 55); case I_WHEAT: return Col(225, 200, 80); case I_SEEDS: return Col(90, 170, 70); case I_BREAD: return Col(205, 160, 95);
    case I_APPLE: return Col(220, 40, 40); case I_WOOL: return Col(240, 240, 240); case I_ARROW: return Col(180, 180, 185); case I_BOW: return Col(140, 95, 50);
    }
    if (id >= I_TOOL && id < I_TOOL + 20) { static const Color TC[4] = { Col(165, 125, 72), Col(135, 135, 140), Col(215, 215, 222), Col(80, 235, 240) }; return TC[(id - I_TOOL) % 4]; }
    return Col(200, 0, 200);
}
static int itemMax(int id) { if (id >= I_TOOL && id < I_TOOL + 20) return 1; if (id == I_BOW) return 1; return 64; }
static bool isPlaceable(int id) { return id == B_DIRT || id == B_STONE || id == B_COBBLE || id == B_LOG || id == B_PLANKS || id == B_LEAVES || id == B_SAND || id == B_GLASS || id == B_TABLE || id == B_FURNACE || id == B_CHEST || id == B_TORCH || id == B_BED; }
static int foodValue(int id) { switch (id) { case I_COOKED: return 45; case I_BREAD: return 30; case I_APPLE: return 14; case I_RAW: return 8; } return 0; }

static bool addItem(int id, int n)
{
    for (int i = 0; i < 36 && n > 0; i++) if (inv[i].id == id && inv[i].n < itemMax(id)) { int a = std::min(n, itemMax(id) - inv[i].n); inv[i].n += a; n -= a; }
    for (int i = 0; i < 36 && n > 0; i++) if (inv[i].id == 0) { int a = std::min(n, itemMax(id)); inv[i].id = id; inv[i].n = a; n -= a; }
    return n == 0;
}
static int countItem(int id) { int c = 0; for (auto& s2 : inv) if (s2.id == id) c += s2.n; return c; }
static void takeItem(int id, int n) { for (auto& s2 : inv) if (s2.id == id && n > 0) { int a = std::min(n, s2.n); s2.n -= a; n -= a; if (s2.n == 0) s2.id = 0; } }

// ---- block properties ----
static float blkHard(int b) {
    switch (b) { case B_GRASS: case B_DIRT: case B_FARM: return 0.6f; case B_SAND: return 0.5f; case B_STONE: return 1.5f; case B_COBBLE: return 2.0f; case B_LOG: case B_PLANKS: return 2.0f;
    case B_LEAVES: return 0.2f; case B_GLASS: return 0.3f; case B_COAL: case B_IRON: case B_DIAM: return 3.0f; case B_TABLE: case B_CHEST: return 2.5f; case B_FURNACE: return 3.5f;
    case B_BEDROCK: case B_PORTAL: return -1.0f; case B_BED: return 0.2f; } return 0.0f; }
static int blkTool(int b) { switch (b) { case B_STONE: case B_COBBLE: case B_COAL: case B_IRON: case B_DIAM: case B_FURNACE: return 1; case B_LOG: case B_PLANKS: case B_TABLE: case B_CHEST: return 2; case B_GRASS: case B_DIRT: case B_SAND: case B_FARM: return 3; } return 0; }
static int blkMinTier(int b) { switch (b) { case B_STONE: case B_COBBLE: case B_COAL: case B_FURNACE: return 0; case B_IRON: return 1; case B_DIAM: return 2; } return -1; }
static bool toolOf(int id, int& ty, int& ti) { if (id >= I_TOOL && id < I_TOOL + 20) { ty = (id - I_TOOL) / 4; ti = (id - I_TOOL) % 4; return true; } ty = ti = -1; return false; }
static bool canHarvest(int b, int held)
{
    int need = blkMinTier(b); if (need < 0) return true;
    int ty, ti; if (!toolOf(held, ty, ti) || ty != 0) return false; return ti >= need;
}
static float mineTime(int b, int held)
{
    float h = blkHard(b); if (h < 0) return 1e9f; if (h == 0) return 0.05f;
    int req = blkTool(b), ty, ti; bool has = toolOf(held, ty, ti);
    bool match = has && ((req == 1 && ty == 0) || (req == 2 && ty == 1) || (req == 3 && ty == 2));
    static const float SP[4] = { 2.0f, 3.5f, 5.0f, 7.0f };
    float sp = match ? SP[ti] : 1.0f;
    if (req == 1 && !canHarvest(b, held)) h *= 3.3f;
    return h / sp * 0.8f;
}

// ---- mesh ----
static void mcDirty(int x, int z)
{
    int cx = x >> 4, cz = z >> 4; if (cx < 0 || cz < 0 || cx > 7 || cz > 7) return;
    chunkDirty[cx][cz] = true;
    if ((x & 15) == 0 && cx > 0) chunkDirty[cx - 1][cz] = true; if ((x & 15) == 15 && cx < 7) chunkDirty[cx + 1][cz] = true;
    if ((z & 15) == 0 && cz > 0) chunkDirty[cx][cz - 1] = true; if ((z & 15) == 15 && cz < 7) chunkDirty[cx][cz + 1] = true;
}
static void mcBuildChunk(int cx, int cz)
{
    static const int FN[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const float FV[6][4][3] = {
        { { 1, 0, 0 }, { 1, 1, 0 }, { 1, 1, 1 }, { 1, 0, 1 } }, { { 0, 0, 1 }, { 0, 1, 1 }, { 0, 1, 0 }, { 0, 0, 0 } },
        { { 0, 1, 0 }, { 0, 1, 1 }, { 1, 1, 1 }, { 1, 1, 0 } }, { { 0, 0, 1 }, { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 1 } },
        { { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 }, { 0, 0, 1 } }, { { 0, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 1, 0, 0 } } };
    static const float SH[6] = { 0.82f, 0.82f, 1.0f, 0.55f, 0.7f, 0.7f };
    std::vector<float> V; std::vector<unsigned char> C;
    for (int y = 0; y < MH; y++) for (int lz = 0; lz < 16; lz++) for (int lx = 0; lx < 16; lx++) {
        int x = cx * 16 + lx, z = cz * 16 + lz, b = mcGet(x, y, z);
        if (!isCube(b)) continue;
        for (int f = 0; f < 6; f++) {
            int nb = mcGet(x + FN[f][0], y + FN[f][1], z + FN[f][2]);
            if (y == 0 && f == 3) continue;
            if (isCube(nb) && nb != B_GLASS) continue;
            if (b == B_GLASS && nb == B_GLASS) continue;
            Color c = f == 2 ? bTop[b] : (f == 3 ? bBot[b] : bSide[b]);
            float j = 0.93f + 0.14f * mh(x * 3 + f, y, z * 7 + f);
            float k = SH[f] * j;
            unsigned char r = (unsigned char)fminf(255.0f, c.r * k), g = (unsigned char)fminf(255.0f, c.g * k), bl = (unsigned char)fminf(255.0f, c.b * k), a = (unsigned char)bMat[b];
            int order[6] = { 0, 1, 2, 0, 2, 3 };
            for (int q = 0; q < 6; q++) {
                const float* v = FV[f][order[q]];
                V.push_back(x + v[0]); V.push_back(y + v[1]); V.push_back(z + v[2]);
                C.push_back(r); C.push_back(g); C.push_back(bl); C.push_back(a);
            }
        }
    }
    if (chunkLoaded[cx][cz]) { UnloadMesh(chunkMesh[cx][cz]); chunkLoaded[cx][cz] = false; }
    chunkDirty[cx][cz] = false;
    if (V.empty()) return;
    Mesh m = { 0 };
    m.vertexCount = (int)(V.size() / 3); m.triangleCount = m.vertexCount / 3;
    m.vertices = (float*)RL_MALLOC(V.size() * sizeof(float)); memcpy(m.vertices, V.data(), V.size() * sizeof(float));
    m.colors = (unsigned char*)RL_MALLOC(C.size()); memcpy(m.colors, C.data(), C.size());
    UploadMesh(&m, false);
    chunkMesh[cx][cz] = m; chunkLoaded[cx][cz] = true;
}
static void mcSet(int x, int y, int z, int b)
{
    if (x < 0 || z < 0 || x >= MW || z >= MD || y < 0 || y >= MH) return;
    int old = MCB[mcIdx(x, y, z)];
    if (isSpecial(old)) for (size_t i = 0; i < specials.size(); i++) if (specials[i].x == x && specials[i].y == y && specials[i].z == z) { specials.erase(specials.begin() + i); break; }
    MCB[mcIdx(x, y, z)] = (unsigned char)b;
    if (isSpecial(b)) specials.push_back(Sp{ x, y, z });
    mcDirty(x, z);
    if (mcOnlineWorld && !mcFromNet) { net::sendBlock(x, y, z, b); netBlocks++; }
}
static void applyNetEdits()
{
    auto& v = net::edits(); mcFromNet = true;
    for (auto& e : v) mcSet(e.x, e.y, e.z, e.b);
    mcFromNet = false; v.clear();
}
static void mcRebuildSpecials() { specials.clear(); for (int y = 0; y < MH; y++) for (int z = 0; z < MD; z++) for (int x = 0; x < MW; x++) if (isSpecial(MCB[mcIdx(x, y, z)])) specials.push_back(Sp{ x, y, z }); }

// ---- generation ----
static void mcGenerate()
{
    mcSeed = mcOnlineWorld ? net::seed() : ((unsigned)time(NULL) & 0xFFFFFF);
    memset(MCB, 0, sizeof(MCB));
    for (int x = 0; x < MW; x++) for (int z = 0; z < MD; z++) {
        int h = (int)(24 + 14 * (fbm2(x * 0.018f, z * 0.018f) - 0.5f) * 2 + 4 * (vn2(x * 0.07f, z * 0.07f) - 0.5f));
        h = std::max(8, std::min(MH - 14, h));
        bool sandy = h < 21;
        for (int y = 0; y <= h; y++) {
            int b;
            if (y == 0) b = B_BEDROCK; else if (y < h - 3) b = B_STONE; else if (y < h) b = sandy ? B_SAND : B_DIRT; else b = sandy ? B_SAND : B_GRASS;
            if (b == B_STONE && y > 4 && y < h - 5 && vn3(x * 0.09f, y * 0.13f, z * 0.09f) > 0.74f) b = B_AIR;
            if (b == B_STONE) {
                float r = mh(x, y, z * 3 + 1);
                if (y < 46 && r < 0.012f) b = B_COAL; else if (y < 32 && r > 0.9930f && r <= 1.0f) b = B_IRON;
                else if (y < 32 && r > 0.986f && r <= 0.9930f) b = B_IRON; else if (y < 14 && r > 0.9965f) b = B_DIAM;
            }
            MCB[mcIdx(x, y, z)] = (unsigned char)b;
        }
    }
    // spawn platform
    for (int x = CX0 - 11; x <= CX0 + 11; x++) for (int z = CZ0 - 11; z <= CZ0 + 11; z++) {
        if ((x - CX0) * (x - CX0) + (z - CZ0) * (z - CZ0) > 110) continue;
        for (int y = 0; y < MH; y++) MCB[mcIdx(x, y, z)] = (unsigned char)(y == 0 ? B_BEDROCK : (y <= 22 ? B_STONE : (y <= 25 ? B_DIRT : (y == SPAWN_Y ? B_GRASS : B_AIR))));
    }
    // trees
    for (int k = 0; k < 300; k++) {
        int x = 4 + (int)(mh(k, 1, 1) * (MW - 8)), z = 4 + (int)(mh(k, 2, 2) * (MD - 8)); int y = mcSurface(x, z);
        if (mcGet(x, y, z) != B_GRASS) continue; if (abs(x - CX0) < 14 && abs(z - CZ0) < 14) continue;
        int th = 4 + (int)(mh(k, 3, 3) * 3);
        for (int i = 1; i <= th; i++) MCB[mcIdx(x, y + i, z)] = B_LOG;
        for (int dy = th - 2; dy <= th + 1; dy++) for (int dx = -2; dx <= 2; dx++) for (int dz = -2; dz <= 2; dz++) {
            int rr = abs(dx) + abs(dz); if (rr > 3 || (dy == th + 1 && rr > 1)) continue; if (dx == 0 && dz == 0 && dy <= th) continue;
            int xx = x + dx, yy = y + dy, zz = z + dz; if (xx < 0 || zz < 0 || xx >= MW || zz >= MD || yy >= MH) continue;
            if (MCB[mcIdx(xx, yy, zz)] == B_AIR) MCB[mcIdx(xx, yy, zz)] = B_LEAVES;
        }
    }
    // flowers
    for (int x = 1; x < MW - 1; x++) for (int z = 1; z < MD - 1; z++) if (mh(x, 77, z) < 0.012f) { int y = mcSurface(x, z); if (mcGet(x, y, z) == B_GRASS && mcGet(x, y + 1, z) == B_AIR) MCB[mcIdx(x, y + 1, z)] = B_FLOWER; }
    // ancient portal near spawn
    for (int xx = 7; xx <= 10; xx++) for (int yy = SPAWN_Y + 1; yy <= SPAWN_Y + 5; yy++) {
        bool border = (xx == 7 || xx == 10 || yy == SPAWN_Y + 1 || yy == SPAWN_Y + 5);
        MCB[mcIdx(CX0 + xx, yy, CZ0 + 8)] = border ? B_COBBLE : B_PORTAL;
    }
    // starter chest with a little help
    MCB[mcIdx(CX0 + 3, SPAWN_Y + 1, CZ0 + 2)] = B_CHEST;
    Chest ch; memset(&ch, 0, sizeof(ch)); ch.x = CX0 + 3; ch.y = SPAWN_Y + 1; ch.z = CZ0 + 2;
    ch.s[0] = Stack{ I_BREAD, 4 }; ch.s[1] = Stack{ B_TORCH, 6 };
    chests.clear(); chests.push_back(ch);
    memset(inv, 0, sizeof(inv)); mcT = 0.08f; mcFood = 100;
}

static bool mcSave()
{
    if (mcOnlineWorld) return false;   // онлайн-мир принадлежит серверу, личное сохранение не трогаем
    FILE* f = fopen("mcworld.sav", "wb"); if (!f) return false;
    int ver = 2; int nc = (int)chests.size();
    fwrite(&ver, 4, 1, f); fwrite(MCB, 1, sizeof(MCB), f); fwrite(inv, sizeof(inv), 1, f); fwrite(&nc, 4, 1, f);
    if (nc) fwrite(chests.data(), sizeof(Chest), nc, f);
    fwrite(&mcT, 4, 1, f); fwrite(&mcFood, 4, 1, f); fwrite(&mcSeed, 4, 1, f);
    fclose(f); return true;
}
static bool mcLoad()
{
    FILE* f = fopen("mcworld.sav", "rb"); if (!f) return false;
    int ver = 0, nc = 0; bool ok = fread(&ver, 4, 1, f) == 1 && ver == 2;
    ok = ok && fread(MCB, 1, sizeof(MCB), f) == sizeof(MCB) && fread(inv, sizeof(inv), 1, f) == 1 && fread(&nc, 4, 1, f) == 1 && nc >= 0 && nc < 500;
    if (ok) { chests.resize(nc); if (nc) ok = fread(chests.data(), sizeof(Chest), nc, f) == (size_t)nc; }
    if (ok) { ok = fread(&mcT, 4, 1, f) == 1 && fread(&mcFood, 4, 1, f) == 1 && fread(&mcSeed, 4, 1, f) == 1; }
    fclose(f); return ok;
}

// ---- physics ----
static bool mcBoxHit(float x, float y, float z, float hw, float h)
{
    for (int xi = (int)floorf(x - hw); xi <= (int)floorf(x + hw); xi++) for (int zi = (int)floorf(z - hw); zi <= (int)floorf(z + hw); zi++)
        for (int yi = (int)floorf(y); yi <= (int)floorf(y + h - 0.001f); yi++) if (isCube(mcGet(xi, yi, zi))) return true;
    return false;
}
static void mcMoveBody(float& x, float& y, float& z, float& vx, float& vy, float& vz, float hw, float h, float dt, bool& ground)
{
    float mxv = fmaxf(fmaxf(fabsf(vx), fabsf(vz)), fabsf(vy)) * dt; int n = std::max(1, (int)ceilf(mxv / 0.35f)); float sdt = dt / n;
    ground = false;
    for (int i = 0; i < n; i++) {
        y += vy * sdt; if (mcBoxHit(x, y, z, hw, h)) { y -= vy * sdt; if (vy < 0) ground = true; vy = 0; }
        x += vx * sdt; if (mcBoxHit(x, y, z, hw, h)) { x -= vx * sdt; vx = 0; }
        z += vz * sdt; if (mcBoxHit(x, y, z, hw, h)) { z -= vz * sdt; vz = 0; }
    }
}
static void mcStepPlayer(Vector3 mv, float dt, bool jump)
{
    float fx = pos.x, fy = pos.y - 1.62f, fz = pos.z, vx = mv.x, vz = mv.z;
    float vy0 = mcVy;
    if (mcGround && jump) mcVy = 8.4f;
    mcVy -= 27.0f * dt; if (mcVy < -40) mcVy = -40;
    mcMoveBody(fx, fy, fz, vx, mcVy, vz, 0.3f, 1.8f, dt, mcGround);
    if (mcGround && vy0 < -15.0f && mcVy == 0) { int dmg = (int)((-vy0 - 14.0f) * 5.0f); if (dmg > 0) { hp -= dmg; hurtT = 0.4f; PlaySound(sHurt); } }
    if (mcGround && fabsf(vy0) < 0.01f) {}
    pos.x = fx; pos.z = fz; pos.y = fy + 1.62f;
    if (pos.y < -10) { pos.x = CX0 + 0.5f; pos.z = CZ0 + 0.5f; pos.y = SPAWN_Y + 1 + 1.62f; mcVy = 0; }
}

// ---- raycast ----
static bool mcRaycast(Vector3 o, Vector3 d, float maxd, int& bx, int& by, int& bz, int& fx, int& fy, int& fz, float* dist = nullptr)
{
    int x = (int)floorf(o.x), y = (int)floorf(o.y), z = (int)floorf(o.z);
    int sx = d.x > 0 ? 1 : -1, sy = d.y > 0 ? 1 : -1, sz = d.z > 0 ? 1 : -1;
    float tdx = d.x != 0 ? fabsf(1.0f / d.x) : 1e9f, tdy = d.y != 0 ? fabsf(1.0f / d.y) : 1e9f, tdz = d.z != 0 ? fabsf(1.0f / d.z) : 1e9f;
    float tmx = d.x != 0 ? ((d.x > 0 ? x + 1 - o.x : o.x - x) * tdx) : 1e9f, tmy = d.y != 0 ? ((d.y > 0 ? y + 1 - o.y : o.y - y) * tdy) : 1e9f, tmz = d.z != 0 ? ((d.z > 0 ? z + 1 - o.z : o.z - z) * tdz) : 1e9f;
    float t = 0; fx = fy = fz = 0;
    for (int i = 0; i < 200; i++) {
        if (mcGet(x, y, z) != B_AIR) { bx = x; by = y; bz = z; if (dist) *dist = t; return true; }
        if (tmx < tmy && tmx < tmz) { x += sx; t = tmx; tmx += tdx; fx = -sx; fy = 0; fz = 0; }
        else if (tmy < tmz) { y += sy; t = tmy; tmy += tdy; fx = 0; fy = -sy; fz = 0; }
        else { z += sz; t = tmz; tmz += tdz; fx = 0; fy = 0; fz = -sz; }
        if (t > maxd) break;
    }
    return false;
}

// ---- recipes ----
struct Recipe { std::string name; int st; std::vector<std::pair<int, int>> in; int outId, outN, special, sp; };
static std::vector<Recipe> RECIPES;
static void initRecipes()
{
    RECIPES.clear();
    auto R = [&](const std::string& n, int st, std::vector<std::pair<int, int>> in, int oid, int on, int spc = 0, int sp = 0) { RECIPES.push_back(Recipe{ n, st, in, oid, on, spc, sp }); };
    R("Доски x4", 0, { { B_LOG, 1 } }, B_PLANKS, 4); R("Палки x4", 0, { { B_PLANKS, 2 } }, I_STICK, 4);
    R("Верстак", 0, { { B_PLANKS, 4 } }, B_TABLE, 1); R("Факелы x4", 0, { { I_STICK, 1 }, { I_COAL, 1 } }, B_TORCH, 4);
    R("Печь", 0, { { B_COBBLE, 8 } }, B_FURNACE, 1); R("Сундук", 0, { { B_PLANKS, 8 } }, B_CHEST, 1); R("Хлеб", 0, { { I_WHEAT, 3 } }, I_BREAD, 1);
    R("Запасы еды x2 (для основной игры)", 0, { { I_BREAD, 2 } }, 0, 2, 3, 0);
    static const int MAT[4] = { B_PLANKS, B_COBBLE, I_INGOT, I_DIAMOND };
    static const int NMAT[5] = { 3, 3, 1, 2, 2 }; static const int NST[5] = { 2, 2, 2, 1, 2 };
    for (int ti = 0; ti < 4; ti++) for (int ty = 0; ty < 5; ty++)
        R(itemName(I_TOOL + ty * 4 + ti), 1, { { MAT[ti], NMAT[ty] }, { I_STICK, NST[ty] } }, I_TOOL + ty * 4 + ti, 1);
    R("Лук", 1, { { I_STICK, 3 }, { I_WOOL, 3 } }, I_BOW, 1); R("Стрелы x4", 1, { { I_STICK, 1 }, { I_COAL, 1 } }, I_ARROW, 4);
    R("Кровать", 1, { { I_WOOL, 3 }, { B_PLANKS, 3 } }, B_BED, 1); R("Стекло x2", 2, { { B_SAND, 2 }, { I_COAL, 1 } }, B_GLASS, 2);
    R("Железо x2 (выплавка)", 2, { { I_IRONORE, 2 }, { I_COAL, 1 } }, I_INGOT, 2); R("Жареное мясо x2", 2, { { I_RAW, 2 }, { I_COAL, 1 } }, I_COOKED, 2);
    R("Уголь (из брёвен)", 2, { { B_LOG, 2 } }, I_COAL, 1);
    R("ОРУЖИЕ: Пистолет", 1, { { I_INGOT, 6 }, { B_PLANKS, 2 } }, 0, 1, 1, 0); R("ОРУЖИЕ: Дробовик", 1, { { I_INGOT, 10 }, { B_PLANKS, 4 } }, 0, 1, 1, 1);
    R("ОРУЖИЕ: Револьвер", 1, { { I_INGOT, 12 }, { I_DIAMOND, 1 } }, 0, 1, 1, 2); R("ОРУЖИЕ: Пистолет-пулемёт", 1, { { I_INGOT, 14 }, { B_PLANKS, 2 } }, 0, 1, 1, 3);
    R("ОРУЖИЕ: Автомат", 1, { { I_INGOT, 20 }, { B_PLANKS, 4 }, { I_DIAMOND, 2 } }, 0, 1, 1, 4); R("ОРУЖИЕ: Пулемёт", 1, { { I_INGOT, 30 }, { I_DIAMOND, 8 } }, 0, 1, 1, 5);
    R("ОРУЖИЕ: Снайперская винтовка", 1, { { I_INGOT, 16 }, { B_PLANKS, 6 }, { I_DIAMOND, 5 } }, 0, 1, 1, 6);
    R("Патроны 9 мм x24", 1, { { I_INGOT, 2 }, { I_COAL, 2 } }, 0, 24, 2, 0); R("Патроны для дробовика x6", 1, { { I_INGOT, 2 }, { I_COAL, 1 } }, 0, 6, 2, 1);
    R("Винтовочные патроны x30", 1, { { I_INGOT, 3 }, { I_COAL, 2 } }, 0, 30, 2, 2); R("Патроны магнум x8", 1, { { I_INGOT, 3 }, { I_DIAMOND, 1 } }, 0, 8, 2, 3);
}
static bool nearBlock(int b, int rad)
{
    int px = (int)floorf(pos.x), py = (int)floorf(pos.y - 1.0f), pz = (int)floorf(pos.z);
    for (int dx = -rad; dx <= rad; dx++) for (int dy = -rad; dy <= rad; dy++) for (int dz = -rad; dz <= rad; dz++) if (mcGet(px + dx, py + dy, pz + dz) == b) return true;
    return false;
}
static bool canCraft(const Recipe& r, bool nt, bool nf)
{
    if (r.st == 1 && !nt) return false; if (r.st == 2 && !nf) return false;
    for (auto& in : r.in) if (countItem(in.first) < in.second) return false;
    return true;
}
static void doCraft(const Recipe& r)
{
    for (auto& in : r.in) takeItem(in.first, in.second);
    if (r.special == 0) { if (!addItem(r.outId, r.outN)) notify("Инвентарь полон!", 2.0f); }
    else if (r.special == 1) giveWeapon(r.sp, true);
    else if (r.special == 2) { ammoRes[r.sp] += r.outN; notify("Патроны изготовлены.", 2.0f); }
    else if (r.special == 3) { rations += r.outN; notify("Запасы еды для основной игры: +" + std::to_string(r.outN), 2.5f); }
    PlaySound(sCoin);
}

// ---- mobs ----
static void mcSpawnMob(int type, float x, float z)
{
    McMob m = {}; m.type = type; m.x = x; m.z = z; m.y = (float)mcSurface((int)x, (int)z) + 1.0f; m.hp = type == 0 ? 20.0f : (type == 1 ? 10.0f : 8.0f); m.face = frand() * 6.28f; m.tx = x; m.tz = z;
    mobs.push_back(m);
}
static float mcDaylight() { return Clamp(sinf(mcT * 6.2832f) * 1.6f + 0.4f, 0.0f, 1.0f); }
static void mcHurtMob(size_t i, float dmg, Vector3 from)
{
    McMob& m = mobs[i]; m.hp -= dmg; m.hurt = 0.3f; hitMark = 0.2f;
    float dx = m.x - from.x, dz = m.z - from.z, d = sqrtf(dx * dx + dz * dz) + 0.001f; m.vx += dx / d * 5.0f; m.vz += dz / d * 5.0f; m.vy = 4.0f;
    if (m.type != 0) m.wt = -3.0f;
    if (m.hp <= 0) {
        if (m.type == 0) { kills++; totalKills++; if (frand() < 0.35f) addItem(I_ARROW, 1 + GetRandomValue(0, 2)); if (frand() < 0.15f) addItem(I_COAL, 1); }
        else { addItem(I_RAW, 1 + GetRandomValue(0, 2)); if (m.type == 2) addItem(I_WOOL, 1 + GetRandomValue(0, 1)); notify("Добыча получена.", 1.5f); }
        mobs.erase(mobs.begin() + i);
    }
}
static int mcMobRay(Vector3 o, Vector3 d, float maxT, float* tOut)
{
    int bi = -1; float best = maxT;
    for (size_t i = 0; i < mobs.size(); i++) {
        float h = mobs[i].type == 0 ? 1.8f : 0.9f, r = mobs[i].type == 0 ? 0.6f : 0.55f;
        Vector3 v = { mobs[i].x - o.x, mobs[i].y + h * 0.5f - o.y, mobs[i].z - o.z };
        float tt = Vector3DotProduct(v, d); if (tt < 0 || tt > best) continue;
        Vector3 perp = Vector3Subtract(v, Vector3Scale(d, tt));
        if (Vector3Length(perp) < r) { best = tt; bi = (int)i; }
    }
    if (tOut) *tOut = best; return bi;
}
static void mcGunPellet(Vector3 d, const Weapon& w)
{
    int bx, by, bz, fx, fy, fz; float bd = w.range;
    if (mcRaycast(pos, d, w.range, bx, by, bz, fx, fy, fz, &bd)) {}
    float tt; int mi = mcMobRay(pos, d, bd, &tt);
    if (mi >= 0) mcHurtMob(mi, w.dmg * Clamp(1.3f - tt / w.range, 0.25f, 1.0f) * 0.6f, pos);
}
static void mcUpdateMobs(float dt)
{
    float dl = mcDaylight(); bool night = dl < 0.3f;
    spawnT2 -= dt;
    if (spawnT2 <= 0) {
        spawnT2 = 2.5f; int nz = 0, na = 0; for (auto& m : mobs) { if (m.type == 0) nz++; else na++; }
        if (night && nz < 9) { float a = frand() * 6.283f, d = 18 + frand() * 16; float x = pos.x + cosf(a) * d, z = pos.z + sinf(a) * d; if (x > 2 && z > 2 && x < MW - 2 && z < MD - 2) { int sy = mcSurface((int)x, (int)z); int b = mcGet((int)x, sy, (int)z); if (b == B_GRASS || b == B_DIRT || b == B_SAND || b == B_STONE) mcSpawnMob(0, x, z); } }
        if (!night && na < 10) { float a = frand() * 6.283f, d = 20 + frand() * 25; float x = pos.x + cosf(a) * d, z = pos.z + sinf(a) * d; if (x > 2 && z > 2 && x < MW - 2 && z < MD - 2 && mcGet((int)x, mcSurface((int)x, (int)z), (int)z) == B_GRASS) mcSpawnMob(1 + GetRandomValue(0, 1), x, z); }
    }
    for (size_t i = 0; i < mobs.size();) {
        McMob& m = mobs[i]; m.hurt = fmaxf(0, m.hurt - dt); m.atk = fmaxf(0, m.atk - dt);
        float dx = pos.x - m.x, dz = pos.z - m.z, dist = sqrtf(dx * dx + dz * dz);
        float wx = 0, wz = 0;
        if (m.type == 0) {
            if (!night) { m.hp -= 2.5f * dt; if (m.hp <= 0) { mobs.erase(mobs.begin() + i); continue; } }
            if (dist > 70) { mobs.erase(mobs.begin() + i); continue; }
            if (dist < 30 && dist > 0.9f) { wx = dx / dist * 2.7f; wz = dz / dist * 2.7f; m.face = atan2f(dx, dz); }
            if (dist < 1.4f && fabsf(pos.y - 1.62f - m.y) < 1.6f && m.atk <= 0) { m.atk = 1.0f; hp -= 10; hurtT = 0.4f; PlaySound(sHurt); }
        } else {
            m.wt -= dt;
            if (m.wt <= 0) { m.tx = m.x + (frand() - 0.5f) * 12; m.tz = m.z + (frand() - 0.5f) * 12; m.wt = 3 + frand() * 4; }
            float tx = m.tx - m.x, tz = m.tz - m.z, td = sqrtf(tx * tx + tz * tz);
            float sp = m.wt < 0 ? 2.5f : 0.9f;
            if (td > 0.4f) { wx = tx / td * sp; wz = tz / td * sp; m.face = atan2f(tx, tz); }
        }
        m.vx = Lerp(m.vx, wx, Clamp(dt * 8, 0, 1)); m.vz = Lerp(m.vz, wz, Clamp(dt * 8, 0, 1));
        if (m.ground && (fabsf(wx) + fabsf(wz)) > 0.1f && mcBoxHit(m.x + wx * 0.12f, m.y + 0.05f, m.z + wz * 0.12f, 0.3f, 0.8f)) m.vy = 7.6f;
        m.vy -= 27.0f * dt;
        mcMoveBody(m.x, m.y, m.z, m.vx, m.vy, m.vz, 0.3f, m.type == 0 ? 1.8f : 0.9f, dt, m.ground);
        if (m.y < -5) { mobs.erase(mobs.begin() + i); continue; }
        i++;
    }
}

// ---- enter / world update ----
static void mcOpenUI(int mode, int chestIdx) { mcUiMode = mode; mcChest = chestIdx; recScroll = 0; st = ST_MCUI; EnableCursor(); }
static void mcEnter()
{
    if (!mcReady) {
        initBlocks(); initRecipes();
        mcOnlineWorld = online;
        if (mcOnlineWorld) { mcGenerate(); applyNetEdits(); }
        else if (!mcLoad()) mcGenerate();
        mcRebuildSpecials();
        for (int cx = 0; cx < 8; cx++) for (int cz = 0; cz < 8; cz++) { chunkLoaded[cx][cz] = false; mcBuildChunk(cx, cz); }
        mobs.clear();
        for (int i = 0; i < 14; i++) { float x = 8 + frand() * (MW - 16), z = 8 + frand() * (MD - 16); if (mcGet((int)x, mcSurface((int)x, (int)z), (int)z) == B_GRASS) mcSpawnMob(1 + GetRandomValue(0, 1), x, z); }
        mcReady = true;
    }
    teleport(L_MC, CX0 + 0.5f, CZ0 - 2.5f, 3.14159f);
    pos.y = SPAWN_Y + 1 + 1.62f; mcVy = 0; gunUp = false; mineT = 0;
}
static void mcDropBlock(int b, int held, int x, int y, int z)
{
    bool ok = canHarvest(b, held);
    switch (b) {
    case B_GRASS: case B_FARM: addItem(B_DIRT, 1); break;
    case B_STONE: if (ok) addItem(B_COBBLE, 1); break;
    case B_COBBLE: case B_FURNACE: if (ok) addItem(b, 1); break;
    case B_COAL: if (ok) addItem(I_COAL, 1); break;
    case B_IRON: if (ok) addItem(I_IRONORE, 1); break;
    case B_DIAM: if (ok) { addItem(I_DIAMOND, 1); notify("Алмаз!", 2.0f); } break;
    case B_LEAVES: if (frand() < 0.08f) addItem(I_APPLE, 1); else if (frand() < 0.2f) addItem(I_STICK, 1); break;
    case B_GLASS: case B_FLOWER: break;
    case B_WHEAT0: case B_WHEAT1: case B_WHEAT2: addItem(I_SEEDS, 1); break;
    case B_WHEAT3: addItem(I_WHEAT, 1); addItem(I_SEEDS, 1 + GetRandomValue(0, 1)); break;
    case B_CHEST:
        for (size_t i = 0; i < chests.size(); i++) if (chests[i].x == x && chests[i].y == y && chests[i].z == z) { for (auto& s2 : chests[i].s) if (s2.id) addItem(s2.id, s2.n); chests.erase(chests.begin() + i); break; }
        addItem(B_CHEST, 1); break;
    default: addItem(b, 1); break;
    }
}
static void mcUpdateWorld(float dt, bool sprinting)
{
    mcT += dt / 420.0f; if (mcT >= 1.0f) mcT -= 1.0f;
    mcFood -= dt * (sprinting ? 0.30f : 0.09f); mcFood = Clamp(mcFood, 0.0f, 100.0f);
    if (mcFood <= 0) { static float starve = 0; starve += dt; if (starve > 1.0f) { starve = 0; hp -= 3; hurtT = 0.3f; } }
    else if (mcFood > 75 && hp < 100 && hp > 0) { static float regen = 0; regen += dt; if (regen > 1.2f) { regen = 0; hp = std::min(100, hp + 3); } }
    for (int k = 0; k < 9; k++) if (IsKeyPressed(KEY_ONE + k)) { sel = k; gunUp = false; }
    { float wh = GetMouseWheelMove(); if (wh != 0 && !gunUp) sel = (sel + (wh > 0 ? 8 : 1)) % 9; }
    if (IsKeyPressed(KEY_I) || IsKeyPressed(KEY_C)) { mcOpenUI(0, -1); return; }
    atkCd = fmaxf(0, atkCd - dt); bowCd = fmaxf(0, bowCd - dt);
    Vector3 f = fwdVec(); Vector3 eye = pos;
    int bx, by, bz, fx, fy, fz; float bdist = 6.0f;
    tgtHit = !camUp && mcRaycast(eye, f, 5.5f, bx, by, bz, fx, fy, fz, &bdist);
    if (tgtHit) { tgtX = bx; tgtY = by; tgtZ = bz; tgtFX = fx; tgtFY = fy; tgtFZ = fz; }
    Stack& hs = inv[sel];
    if (!gunUp && !camUp) {
        // attack mob
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && atkCd <= 0) {
            float tt; int mi = mcMobRay(eye, f, 3.6f, &tt);
            { float pt = 0; bool hd = false; int pid = pvpHitScan(eye, f, 3.6f, &pt, &hd);
              if (pid >= 0 && (mi < 0 || pt < tt) && (!tgtHit || pt < bdist)) {
                  int ty, ti; float dmg = 3.0f; if (toolOf(hs.id, ty, ti)) { static const float D[5] = { 6.0f, 8.0f, 5.0f, 10.0f, 4.0f }; dmg = D[ty] + ti * 2.0f; }
                  net::sendHit(pid, (int)(dmg + 0.5f)); hitMark = 0.2f; atkCd = 0.45f; PlaySound(sShutter); mi = -1;
              } }
            if (mi >= 0 && (!tgtHit || tt < bdist)) {
                int ty, ti; float dmg = 1.0f; if (toolOf(hs.id, ty, ti)) { static const float D[5] = { 2.5f, 3.5f, 2.0f, 4.0f, 1.5f }; dmg = D[ty] + ti * (ty == 3 ? 1.0f : 0.8f) + (ty == 3 ? 0 : 0); }
                mcHurtMob(mi, dmg, eye); atkCd = 0.45f; PlaySound(sShutter);
            }
        }
        // mine
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && tgtHit) {
            int b = mcGet(tgtX, tgtY, tgtZ);
            if (mineX != tgtX || mineY != tgtY || mineZ != tgtZ) { mineX = tgtX; mineY = tgtY; mineZ = tgtZ; mineT = 0; }
            mineT += dt;
            if (mineT >= mineTime(b, hs.id)) {
                mcDropBlock(b, hs.id, tgtX, tgtY, tgtZ);
                mcSet(tgtX, tgtY, tgtZ, B_AIR);
                int up = mcGet(tgtX, tgtY + 1, tgtZ);
                if (isSpecial(up) && up != B_BED) { mcDropBlock(up, 0, tgtX, tgtY + 1, tgtZ); mcSet(tgtX, tgtY + 1, tgtZ, B_AIR); }
                SetSoundPitch(sStep, 0.6f); PlaySound(sStep); mineT = 0; mineX = -1;
            }
        } else mineT = 0;
        // use / place
        if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
            int tb = tgtHit ? mcGet(tgtX, tgtY, tgtZ) : 0;
            int ty, ti; bool tool = toolOf(hs.id, ty, ti);
            if (tgtHit && tb == B_CHEST) { for (size_t i = 0; i < chests.size(); i++) if (chests[i].x == tgtX && chests[i].y == tgtY && chests[i].z == tgtZ) { mcOpenUI(1, (int)i); return; } }
            else if (tgtHit && (tb == B_TABLE || tb == B_FURNACE)) { mcOpenUI(0, -1); return; }
            else if (tgtHit && tb == B_BED) {
                if (mcDaylight() < 0.35f) { mcT = 0.02f; mobs.erase(std::remove_if(mobs.begin(), mobs.end(), [](const McMob& m) { return m.type == 0; }), mobs.end()); notify("Вы поспали. Наступило утро.", 3.0f); hp = std::min(100, hp + 20); }
                else notify("Спать можно только ночью.", 2.0f);
            }
            else if (hs.id == I_BOW && bowCd <= 0 && countItem(I_ARROW) > 0) {
                takeItem(I_ARROW, 1); bowCd = 0.8f; PlaySound(sShutter);
                float tt; int mi = mcMobRay(eye, f, 45.0f, &tt); float bd2 = 45; int a1, a2, a3, a4, a5, a6; mcRaycast(eye, f, 45.0f, a1, a2, a3, a4, a5, a6, &bd2);
                if (mi >= 0 && tt < bd2) mcHurtMob(mi, 7.0f, eye);
            }
            else if (foodValue(hs.id) > 0 && mcFood < 96) { mcFood = fminf(100, mcFood + foodValue(hs.id)); hs.n--; if (hs.n <= 0) hs.id = 0; PlaySound(sCoin); }
            else if (tool && ty == 4 && tgtHit && (tb == B_GRASS || tb == B_DIRT) && mcGet(tgtX, tgtY + 1, tgtZ) == B_AIR) { mcSet(tgtX, tgtY, tgtZ, B_FARM); SetSoundPitch(sStep, 0.8f); PlaySound(sStep); }
            else if (hs.id == I_SEEDS && tgtHit && tb == B_FARM && mcGet(tgtX, tgtY + 1, tgtZ) == B_AIR) { mcSet(tgtX, tgtY + 1, tgtZ, B_WHEAT0); hs.n--; if (hs.n <= 0) hs.id = 0; PlaySound(sBlip); }
            else if (isPlaceable(hs.id) && tgtHit) {
                int px = tgtX + tgtFX, py = tgtY + tgtFY, pz = tgtZ + tgtFZ;
                bool free = mcGet(px, py, pz) == B_AIR;
                float feet = pos.y - 1.62f;
                bool hit = isCube(hs.id) && (px + 1 > pos.x - 0.3f && px < pos.x + 0.3f && pz + 1 > pos.z - 0.3f && pz < pos.z + 0.3f && py + 1 > feet && py < feet + 1.8f);
                if (free && !hit) {
                    mcSet(px, py, pz, hs.id);
                    if (hs.id == B_CHEST) { Chest ch; memset(&ch, 0, sizeof(ch)); ch.x = px; ch.y = py; ch.z = pz; chests.push_back(ch); }
                    hs.n--; if (hs.n <= 0) hs.id = 0; SetSoundPitch(sStep, 1.2f); PlaySound(sStep);
                }
            }
        }
    }
    // crops
    cropT += dt;
    if (cropT > 2.0f) {
        cropT = 0;
        for (size_t i = 0; i < specials.size(); i++) { Sp sp = specials[i]; int b = mcGet(sp.x, sp.y, sp.z); if (b >= B_WHEAT0 && b < B_WHEAT3 && frand() < 0.12f && mcGet(sp.x, sp.y - 1, sp.z) == B_FARM) MCB[mcIdx(sp.x, sp.y, sp.z)] = (unsigned char)(b + 1); }
    }
    mcUpdateMobs(dt);
    saveT += dt; if (saveT > 90.0f) { saveT = 0; mcSave(); }
    int rb = 0; for (int cx = 0; cx < 8 && rb < 3; cx++) for (int cz = 0; cz < 8 && rb < 3; cz++) if (chunkDirty[cx][cz]) { mcBuildChunk(cx, cz); rb++; }
}

struct LC { Vector3 p, c; };
static void sunLight(Vector3* lp, Vector3* lc, Vector3 col)
{
    lp[0] = Vector3{ pos.x + 40, pos.y + 70, pos.z + 30 }; lc[0] = Vector3Scale(col, 2200.0f);
}
static const Vector3 TORCH[6] = { { 481, 2.0f, -6 }, { 481, 2.0f, 6 }, { 499, 2.0f, -6 }, { 499, 2.0f, 6 }, { 490, 2.2f, -9.3f }, { 490, 2.2f, 9.3f } };
static void setupLightsDream(Loc l, float t, Vector3* lp, Vector3* lc, Vector3& amb, float& fogK, Vector3& fogC)
{
    switch (l) {
    case L_FARM:
        amb = Vector3{ 0.38f, 0.42f, 0.52f }; fogK = 0.007f; fogC = Vector3{ 0.62f, 0.78f, 0.95f }; skyCol = Col(158, 199, 242);
        sunLight(lp, lc, Vector3{ 1.0f, 0.95f, 0.8f }); break;
    case L_HOUSE:
        amb = Vector3{ 0.12f, 0.1f, 0.09f }; fogK = 0.05f; fogC = Vector3{ 0.03f, 0.025f, 0.02f };
        lp[0] = Vector3{ 284, 2.2f, 0 }; lc[0] = Vector3{ 2.4f, 1.7f, 1.0f };
        lp[1] = Vector3{ 287, 1.4f, 0.5f }; lc[1] = Vector3{ 1.0f, 1.3f, 1.8f }; break;
    case L_BASE:
        amb = Vector3{ 0.03f, 0.03f, 0.04f }; fogK = 0.06f; fogC = Vector3{ 0.01f, 0.008f, 0.015f };
        lp[0] = Vector3{ 303, 2.0f, 0.5f }; lc[0] = Vector3Scale(Vector3{ 1.4f, 1.0f, 0.5f }, (sinf(t * 9.0f) * sinf(t * 2.3f) > -0.6f) ? 1.0f : 0.3f);
        lp[1] = Vector3{ 303, 1.2f, -2.4f }; lc[1] = Vector3{ 1.4f, 0.4f, 2.4f }; break;
    case L_FOREST:
        amb = Vector3{ 0.42f, 0.46f, 0.38f }; fogK = 0.017f; fogC = Vector3{ 0.80f, 0.82f, 0.72f }; skyCol = Col(204, 209, 184);
        sunLight(lp, lc, Vector3{ 1.0f, 0.82f, 0.55f }); break;
    case L_MAZE:
        amb = Vector3{ 0.3f, 0.23f, 0.36f }; fogK = 0.02f; fogC = Vector3{ 0.5f, 0.35f, 0.55f }; skyCol = Col(128, 90, 140);
        sunLight(lp, lc, Vector3{ 1.0f, 0.6f, 0.7f }); break;
    case L_CASTLE: {
        amb = Vector3{ 0.06f, 0.05f, 0.06f }; fogK = 0.04f; fogC = Vector3{ 0.01f, 0.008f, 0.01f };
        std::vector<LC> c;
        for (int i = 0; i < 6; i++) c.push_back({ TORCH[i], Vector3Scale(Vector3{ 3.0f, 1.5f, 0.5f }, 0.8f + 0.2f * sinf(t * 10.0f + i * 2.0f)) });
        std::sort(c.begin(), c.end(), [](const LC& a, const LC& b) { return Vector3DistanceSqr(a.p, pos) < Vector3DistanceSqr(b.p, pos); });
        for (int i = 0; i < 3; i++) { lp[i] = c[i].p; lc[i] = c[i].c; }
        lp[3] = Vector3{ 490, 1.3f, -9.0f }; lc[3] = Vector3{ 1.2f, 0.4f, 2.0f }; break; }
    case L_MC: {
        float a = mcT * 6.2832f, sy = sinf(a), dl = mcDaylight();
        amb = Vector3Lerp(Vector3{ 0.05f, 0.06f, 0.12f }, Vector3{ 0.52f, 0.57f, 0.68f }, dl);
        Vector3 fc = Vector3Lerp(Vector3{ 0.02f, 0.03f, 0.07f }, Vector3{ 0.62f, 0.78f, 0.95f }, dl);
        float dusk = Clamp(1.0f - fabsf(sy) * 4.0f, 0.0f, 1.0f) * 0.6f; fc = Vector3Lerp(fc, Vector3{ 0.95f, 0.5f, 0.3f }, dusk);
        fogC = fc; fogK = 0.011f + (1.0f - dl) * 0.012f; skyCol = Col((int)(fc.x * 255), (int)(fc.y * 255), (int)(fc.z * 255));
        if (sy > -0.05f) { lp[0] = Vector3{ pos.x + cosf(a) * 70, pos.y + sy * 70, pos.z + 25 }; lc[0] = Vector3Scale(Vector3{ 1.0f, 0.95f, 0.8f }, 2200.0f * dl); }
        else { lp[0] = Vector3{ pos.x - cosf(a) * 70, pos.y - sy * 70, pos.z + 25 }; lc[0] = Vector3Scale(Vector3{ 0.5f, 0.6f, 1.0f }, 450.0f); }
        std::vector<LC> c;
        for (auto& sp : specials) if (MCB[mcIdx(sp.x, sp.y, sp.z)] == B_TORCH && fabsf(sp.x - pos.x) < 22 && fabsf(sp.z - pos.z) < 22)
            c.push_back({ Vector3{ sp.x + 0.5f, sp.y + 0.9f, sp.z + 0.5f }, Vector3Scale(Vector3{ 3.4f, 2.2f, 0.8f }, 0.9f + 0.1f * sinf(t * 12.0f + sp.x)) });
        std::sort(c.begin(), c.end(), [](const LC& a2, const LC& b2) { return Vector3DistanceSqr(a2.p, pos) < Vector3DistanceSqr(b2.p, pos); });
        for (int i = 0; i < 3 && i < (int)c.size(); i++) { lp[i + 1] = c[i].p; lc[i + 1] = c[i].c; }
        break; }
    case L_REALM: {
        const Theme& th = THEMES[realmIdx % 7];
        amb = th.amb; fogK = th.fogK; fogC = th.fogC; skyCol = th.sky;
        if (th.sun.x > 0) sunLight(lp, lc, th.sun);
        else {
            std::vector<LC> c;
            for (auto& l2 : rlamps) if (fabsf(l2.x - pos.x) < 45) c.push_back({ Vector3{ l2.x, 4.2f, l2.z }, Vector3Scale(th.lamp, (sinf(t * 21.0f + l2.x) > -0.7f) ? 1.0f : 0.25f) });
            std::sort(c.begin(), c.end(), [](const LC& a, const LC& b) { return Vector3DistanceSqr(a.p, pos) < Vector3DistanceSqr(b.p, pos); });
            for (int i = 0; i < 3 && i < (int)c.size(); i++) { lp[i] = c[i].p; lc[i] = c[i].c; }
        }
        lp[3] = Vector3Add(pos, Vector3Scale(fwdVec(), 0.6f));
        lc[3] = Vector3Scale(Vector3{ 2.4f, 2.4f, 2.1f }, (th.sun.x > 0 ? 0.4f : 0.9f) + 0.1f * sinf(t * 40.0f));
        break; }
    case L_CITY:
        if (cityPhase == 0) {
            amb = Vector3{ 0.4f, 0.44f, 0.52f }; fogK = 0.008f; fogC = Vector3{ 0.7f, 0.82f, 0.95f }; skyCol = Col(170, 205, 240);
            sunLight(lp, lc, Vector3{ 1.0f, 0.97f, 0.85f });
        } else {
            amb = Vector3{ 0.2f, 0.09f, 0.07f }; fogK = 0.035f; fogC = Vector3{ 0.32f, 0.12f, 0.09f }; skyCol = Col(82, 31, 23);
            std::vector<LC> c;
            for (int i = 0; i < 3; i++) c.push_back({ Vector3{ BARREL[i][0], 1.3f, BARREL[i][1] }, Vector3Scale(Vector3{ 5.0f, 1.8f, 0.5f }, 0.8f + 0.2f * sinf(t * 9.0f + i)) });
            c.push_back({ Vector3{ 88, 3, 0 }, Vector3{ 6.0f, 2.0f, 0.4f } });
            std::sort(c.begin(), c.end(), [](const LC& a, const LC& b) { return Vector3DistanceSqr(a.p, pos) < Vector3DistanceSqr(b.p, pos); });
            for (int i = 0; i < 3; i++) { lp[i] = c[i].p; lc[i] = c[i].c; }
            lp[3] = Vector3Add(pos, Vector3Scale(fwdVec(), 0.6f)); lc[3] = Vector3{ 1.8f, 1.5f, 1.3f };
        }
        break;
    default: break;
    }
}


static void addZombie(float x, float z)
{
    Npc n = {}; int r = GetRandomValue(0, 99); float lv = (float)realmIdx;
    if (r < 10 + (int)fminf(14.0f, lv * 1.5f)) { n.kind = 4; n.sc = 1.45f; n.hp = 170 + lv * 14; n.spd = 2.3f + lv * 0.02f; }
    else if (r < 48) { n.kind = 3; n.sc = 1.0f; n.hp = 24 + lv * 2; n.spd = 4.0f + lv * 0.04f; }
    else { n.kind = 2; n.sc = 1.0f; n.hp = 46 + lv * 3; n.spd = 1.8f + lv * 0.03f; }
    n.spd = fminf(5.0f, n.spd * (0.9f + frand() * 0.25f));
    n.x = x; n.z = z; n.tx = x; n.tz = z; n.hostile = true; n.face = frand() * 6.28f;
    n.skin = GetRandomValue(0, 4); n.hair = GetRandomValue(0, 4); n.shirt = GetRandomValue(0, 4);
    npcs.push_back(n);
}
static int aliveZ() { int c = 0; for (auto& n : npcs) if (!n.dead) c++; return c; }
static void spawnRealm()
{
    npcs.clear(); hordeT = 22; groanT = 3;
    int cnt = std::min(40, 14 + realmIdx * 3);
    for (int i = 0; i < cnt; i++) {
        float x = RX0 + 24 + frand() * 226, z = -14 + frand() * 28;
        if (walkable(x, z)) addZombie(x, z);
    }
    for (auto& f : flakes) { f.x = pos.x + (frand() - 0.5f) * 28; f.y = frand() * 10; f.z = pos.z + (frand() - 0.5f) * 28; }
}
static void giveWeapon(int id, bool announce)
{
    const Weapon& w = WEAPONS[id];
    if (!hasW[id]) { hasW[id] = true; magW[id] = w.mag; ammoRes[w.ammoType] += w.mag * 2; curW = id; gunUp = true; camUp = false; PlaySound(sPump); if (announce) notify(std::string("Найдено оружие: ") + w.name + "! [1-7 / колесо мыши — смена]", 5.0f); }
    else { ammoRes[w.ammoType] += w.mag; if (announce) notify(std::string("Патроны для: ") + w.name, 2.0f); }
}
static void updatePicks()
{
    for (auto& pk : picks) {
        if (pk.taken || pk.loc != loc) continue;
        if (Vector2Distance(Vector2{ pk.x, pk.z }, Vector2{ pos.x, pos.z }) > 1.6f) continue;
        if (pk.type == 2 && hp >= 100) continue;
        pk.taken = true; PlaySound(sCoin);
        if (pk.type == 0) giveWeapon(pk.id, true);
        else if (pk.type == 1) { int amt[4] = { 30, 8, 40, 8 }; ammoRes[pk.id] += amt[pk.id]; notify("Подобраны патроны.", 1.8f); }
        else if (pk.type == 2) { hp = std::min(100, hp + 40); notify("Аптечка: +40 здоровья.", 2.0f); }
        else { int m = 10 + GetRandomValue(0, 20); money += m; notify("Найдено денег: " + std::to_string(m) + " руб.", 1.8f); }
    }
}
static void updateRealm(float dt)
{
    const Theme& th = THEMES[realmIdx % 7];
    updateNpcs(dt);
    // keep zombies from stacking
    for (size_t i = 0; i < npcs.size(); i++) if (npcs[i].kind >= 2 && !npcs[i].dead)
        for (size_t j = i + 1; j < npcs.size(); j++) if (npcs[j].kind >= 2 && !npcs[j].dead) {
            float dx = npcs[j].x - npcs[i].x, dz = npcs[j].z - npcs[i].z, d2 = dx * dx + dz * dz;
            if (d2 < 0.64f && d2 > 0.0001f) { float d = sqrtf(d2), push = (0.8f - d) * 0.5f; npcs[i].x -= dx / d * push; npcs[i].z -= dz / d * push; npcs[j].x += dx / d * push; npcs[j].z += dz / d * push; }
        }
    if (th.flags & F_RAIN) updateSnow(dt, 14.0f, 2.0f); else if (th.flags & F_SNOW) updateSnow(dt, 1.4f, 1.2f); else updateSnow(dt, 0.4f, 0.3f);
    hordeT -= dt;
    if (hordeT <= 0) {
        hordeT = 26 + frand() * 14;
        if (aliveZ() < 55) {
            int n = std::min(22, 8 + realmIdx * 2), made = 0;
            for (int tries = 0; tries < n * 6 && made < n; tries++) {
                float a = frand() * 6.283f, d = 26 + frand() * 10, x = pos.x + cosf(a) * d, z = pos.z + sinf(a) * d;
                if (walkable(x, z)) { addZombie(x, z); npcs.back().aggro = true; made++; }
            }
            SetSoundVolume(sGroan, 1.0f); PlaySound(sGroan); PlaySound(sBoom); notify("ОРДА! Они бегут на звук!", 3.0f);
        }
    }
    groanT -= dt;
    if (groanT <= 0) {
        groanT = 1.2f + frand() * 2.0f; float best = 1e9f;
        for (auto& n : npcs) if (!n.dead && n.kind >= 2) best = fminf(best, Vector2Distance(Vector2{ n.x, n.z }, Vector2{ pos.x, pos.z }));
        if (best < 32) { SetSoundVolume(sGroan, Clamp(1.1f - best / 32.0f, 0.1f, 0.9f)); SetSoundPitch(sGroan, 0.8f + frand() * 0.5f); PlaySound(sGroan); }
    }
}
// ---- quests ----
static const char* QN[13] = { "Репортёр", "Фермер", "Свидетель", "Охотник", "Арсенал", "Вечный путь I", "Вечный путь II", "Мясник", "Фотограф", "Выживший", "Сосед", "Строитель", "Болтун" };
static const char* QD[13] = { "Опубликуйте 3 репортажа в блоге", "Войдите в древний портал в мире кубов", "Увидьте атомный взрыв в городе до катастрофы", "Убейте 30 врагов", "Соберите 5 видов оружия", "Дойдите до 4-го мира на бесконечной дороге", "Дойдите до 8-го мира на дороге", "Убейте 200 врагов", "Сфотографируйте 5 аномалий", "Доживите до 5-го дня", "(онлайн) Встретьте друга в общем мире", "(онлайн) Поставьте или сломайте 100 блоков в общем мире кубов", "(онлайн) Отправьте 10 сообщений в чат (T)" };
static const int QG[13] = { 3, 1, 1, 30, 5, 4, 8, 200, 5, 5, 1, 100, 10 };
static const char* QR[13] = { "+80 руб.", "+100 руб.", "+50 руб. и аптечка", "+патроны", "+патроны к винтовке", "+150 руб.", "+400 руб.", "+500 руб.", "+100 руб.", "+120 руб.", "+150 руб.", "+200 руб.", "+100 руб." };
static int questProg(int i)
{
    switch (i) {
    case 0: return reports; case 1: return hasKey ? 1 : 0; case 2: return sawBomb ? 1 : 0; case 3: return totalKills;
    case 4: { int c = 0; for (int k = 0; k < 7; k++) c += hasW[k] ? 1 : 0; return c; }
    case 5: case 6: return realmMax + 1; case 7: return totalKills; case 8: return totalPhotos; case 9: return day;
    case 10: return metFriend ? 1 : 0; case 11: return netBlocks; case 12: return chatSent;
    }
    return 0;
}
static void checkQuests()
{
    for (int i = 0; i < 13; i++) if (!questDone[i] && questProg(i) >= QG[i]) {
        questDone[i] = true; PlaySound(sCoin);
        switch (i) {
        case 0: money += 80; break; case 1: money += 100; break; case 2: money += 50; hp = std::min(100, hp + 40); break;
        case 3: ammoRes[1] += 8; ammoRes[0] += 30; break; case 4: ammoRes[2] += 60; break; case 5: money += 150; break;
        case 6: money += 400; break; case 7: money += 500; break; case 8: money += 100; break; case 9: money += 120; break;
        case 10: money += 150; break; case 11: money += 200; break; case 12: money += 100; break;
        }
        notify(std::string("Квест выполнен: «") + QN[i] + "» — " + QR[i], 6.0f);
    }
}
// ---- settings ----
static void saveSettings() { FILE* f = fopen("settings.cfg", "w"); if (f) { fprintf(f, "%.2f %.0f %.2f %d %d\n", mouseSens, fovBase, masterVol, rainOn ? 1 : 0, invertY ? 1 : 0); fclose(f); } }
static void loadSettings() { FILE* f = fopen("settings.cfg", "r"); if (f) { float a, b, c; int d, e; if (fscanf(f, "%f %f %f %d %d", &a, &b, &c, &d, &e) == 5) { mouseSens = Clamp(a, 0.2f, 4.0f); fovBase = Clamp(b, 60.0f, 100.0f); masterVol = Clamp(c, 0.0f, 1.0f); rainOn = d != 0; invertY = e != 0; } fclose(f); } }

// ---- lights per location ----
static void setupLights(Loc l, float t, Vector3* lp, Vector3* lc, Vector3& amb, float& fogK, Vector3& fogC)
{
    for (int i = 0; i < 5; i++) { lp[i] = Vector3{ pos.x, 2.0f, pos.z }; lc[i] = Vector3{ 0, 0, 0 }; }
    skyCol = Col(3, 4, 6);
    if (l >= L_FARM) setupLightsDream(l, t, lp, lc, amb, fogK, fogC);
    else if (l == L_FLAT) {
        amb = Vector3{ 0.04f, 0.045f, 0.06f }; fogK = 0.045f; fogC = Vector3{ 0.008f, 0.01f, 0.014f };
        const Vector3 baseP[4] = { { 0, 2.2f, -0.5f }, { 3.2f, 2.2f, -3.0f }, { -2.7f, 1.4f, -0.5f }, { -2.3f, 2.2f, -3.2f } };
        const Vector3 baseC[4] = { { 0.9f, 1.15f, 0.9f }, { 2.4f, 1.8f, 0.95f }, { 1.5f, 0.95f, 0.5f }, { 0.9f, 1.15f, 1.5f } };
        for (int i = 0; i < 4; i++) {
            float k = 1.0f;
            if (i == R_BATH) k = 0.65f + 0.35f * (sinf(t * 13.0f) * sinf(t * 5.3f) > -0.3f ? 1.0f : 0.1f);
            bool an = false;
            for (auto& a : anoms) if (a.room == i) {
                an = true; float f = (sinf(t * 37.0f) * sinf(t * 23.0f) > 0.0f) ? 1.0f : 0.08f; k *= 0.35f + 0.65f * f;
            }
            lp[i] = baseP[i]; lc[i] = Vector3Scale(baseC[i], k);
            if (an) lc[i] = Vector3{ lc[i].x * 1.4f, lc[i].y * 0.5f, lc[i].z * 0.45f };
        }
    } else if (l == L_STAIRS) {
        amb = Vector3{ 0.03f, 0.035f, 0.045f }; fogK = 0.06f; fogC = Vector3{ 0.01f, 0.012f, 0.012f };
        float fl = (sinf(t * 11.0f) * sinf(t * 4.3f) > -0.4f) ? 1.0f : 0.15f;
        lp[0] = Vector3{ 22.2f, 2.3f, -2.5f }; lc[0] = Vector3{ 1.1f * fl, 1.35f * fl, 1.0f * fl };
        lp[1] = Vector3{ 22.5f, -0.5f, 4.5f }; lc[1] = Vector3{ 1.6f, 0.18f, 0.1f };
        if (floorNo == 1) { lp[2] = Vector3{ 22.0f, 1.6f, -5.0f }; lc[2] = Vector3{ 0.9f, 1.3f, 1.9f }; }
    } else if (l == L_SHOP) {
        amb = Vector3{ 0.05f, 0.05f, 0.055f }; fogK = 0.05f; fogC = Vector3{ 0.01f, 0.01f, 0.012f };
        float fl = (sinf(t * 17.0f) * sinf(t * 3.1f) > -0.8f) ? 1.0f : 0.55f;
        lp[0] = Vector3{ 123.5f, 2.3f, -0.5f }; lc[0] = Vector3{ 2.2f * fl, 2.2f * fl, 1.9f * fl };
        lp[1] = Vector3{ 123.5f, 1.6f, -4.0f }; lc[1] = Vector3{ 1.6f, 0.35f, 0.8f };
        lp[2] = Vector3{ 126.0f, 1.0f, 0.0f }; lc[2] = Vector3{ 0.6f, 1.1f, 1.5f };
    } else if (l == L_STREET) {
        skyCol = Col(20, 24, 33);
        amb = Vector3{ 0.2f, 0.24f, 0.34f }; fogK = 0.03f; fogC = Vector3{ 0.08f, 0.095f, 0.13f };
        std::vector<LC> c;
        c.push_back({ Vector3{ 60, 4.2f, 8.5f }, Vector3Scale(Vector3{ 4.5f, 4.0f, 2.8f }, (sinf(t * 21.0f) > -0.6f) ? 1.0f : 0.2f) });
        c.push_back({ Vector3{ 74, 4.2f, -8.5f }, Vector3{ 4.5f, 4.0f, 2.8f } });
        for (int i = 0; i < 3; i++) c.push_back({ Vector3{ BARREL[i][0], 1.3f, BARREL[i][1] }, Vector3Scale(Vector3{ 5.0f, 2.2f, 0.7f }, 0.8f + 0.2f * sinf(t * 9.0f + i)) });
        c.push_back({ Vector3{ 77, 1.8f, -19.0f }, Vector3{ 4.0f, 3.0f, 1.6f } });
        c.push_back({ Vector3{ 41.5f, 2.0f, 0 }, Vector3{ 2.2f, 3.0f, 3.8f } });
        c.push_back({ Vector3{ 88, 3, 0 }, Vector3Scale(Vector3{ 6.0f, 2.4f, 0.6f }, 0.8f + 0.2f * sinf(t * 7.0f)) });
        for (auto& a : anoms) if (a.room == 4) c.push_back({ Vector3{ a.x, 1.5f, a.z }, Vector3Scale(Vector3{ 4.0f, 0.3f, 0.2f }, (sinf(t * 31.0f) * sinf(t * 17.0f) > -0.3f) ? 1.0f : 0.1f) });
        std::sort(c.begin(), c.end(), [](const LC& a, const LC& b) { return Vector3DistanceSqr(a.p, pos) < Vector3DistanceSqr(b.p, pos); });
        for (int i = 0; i < 3 && i < (int)c.size(); i++) { lp[i] = c[i].p; lc[i] = c[i].c; }
        lp[3] = Vector3Add(pos, Vector3Scale(fwdVec(), 0.6f));
        lc[3] = Vector3Scale(Vector3{ 2.4f, 2.4f, 2.1f }, 0.9f + 0.1f * sinf(t * 40.0f));
    }
    float mf = Clamp(muzzle / 0.12f, 0, 1);
    lp[4] = Vector3Add(pos, Vector3Scale(fwdVec(), 0.3f));
    lc[4] = Vector3Add(Vector3Scale(Vector3{ 7.0f, 7.0f, 6.5f }, flashAmt * flashAmt), Vector3Scale(Vector3{ 8.0f, 4.5f, 2.0f }, mf * mf));
}

// ----------------------------------------------------------------------------
//  Scene drawing
// ----------------------------------------------------------------------------
static const float WH = 2.5f, WT = 0.12f;
static void wallX(float x, float z1, float z2, Color c) { DrawCube(Vector3{ x, WH / 2, (z1 + z2) / 2 }, WT, WH, fabsf(z2 - z1), c); }
static void wallZ(float z, float x1, float x2, Color c) { DrawCube(Vector3{ (x1 + x2) / 2, WH / 2, z }, fabsf(x2 - x1), WH, WT, c); }
static void lintelX(float x, float z1, float z2, Color c) { DrawCube(Vector3{ x, 2.3f, (z1 + z2) / 2 }, WT, 0.4f, fabsf(z2 - z1), c); }

static void drawPerson(float x, float z, float faceX, float faceZ, const Guest& g, float t, float sc = 1.0f, bool reach = false)
{
    float ang = atan2f(faceX - x, faceZ - z) * RAD2DEG;
    Color sk = SKIN[g.skin];
    if (g.mutant) { float k = g.tell * 0.7f; sk = Col((int)(sk.r + (150 - sk.r) * k), (int)(sk.g + (155 - sk.g) * k), (int)(sk.b + (150 - sk.b) * k)); }
    Color hr = HAIR[g.hair], sh = SHIRT[g.shirt];
    float sway = g.mutant ? 0.0f : sinf(t * 1.3f + g.spot) * 0.01f;
    float tilt = g.mutant ? 9.0f + 5.0f * sinf(t * 0.4f) : 0.0f;
    rlPushMatrix();
    rlTranslatef(x, sway, z);
    rlRotatef(ang, 0, 1, 0);
    rlScalef(sc, sc, sc);
    DrawCube(Vector3{ -0.1f, 0.4f, 0 }, 0.16f, 0.8f, 0.2f, Col(40, 40, 55, M_PLAIN));
    DrawCube(Vector3{ 0.1f, 0.4f, 0 }, 0.16f, 0.8f, 0.2f, Col(40, 40, 55, M_PLAIN));
    DrawCube(Vector3{ 0, 1.15f, 0 }, 0.5f, 0.7f, 0.26f, Col(sh.r, sh.g, sh.b, M_PLAIN));
    if (reach) {
        DrawCube(Vector3{ -0.33f, 1.3f, 0.35f }, 0.12f, 0.14f, 0.75f, Col(sk.r, sk.g, sk.b, M_PLAIN));
        DrawCube(Vector3{ 0.33f, 1.3f, 0.35f }, 0.12f, 0.14f, 0.75f, Col(sk.r, sk.g, sk.b, M_PLAIN));
    } else {
        DrawCube(Vector3{ -0.33f, 1.1f, 0 }, 0.12f, 0.65f, 0.14f, Col(sh.r, sh.g, sh.b, M_PLAIN));
        DrawCube(Vector3{ 0.33f, 1.1f, 0 }, 0.12f, 0.65f, 0.14f, Col(sh.r, sh.g, sh.b, M_PLAIN));
    }
    rlPushMatrix();
    rlTranslatef(0, 1.65f, 0);
    rlRotatef(tilt, 0, 0, 1);
    DrawCube(Vector3{ 0, 0, 0 }, 0.26f, 0.3f, 0.26f, Col(sk.r, sk.g, sk.b, M_PLAIN));
    DrawCube(Vector3{ 0, 0.14f, -0.02f }, 0.28f, 0.08f, 0.28f, Col(hr.r, hr.g, hr.b, M_PLAIN));
    if (g.mutant) {
        DrawCube(Vector3{ -0.06f, 0.03f, 0.135f }, 0.06f, 0.035f, 0.02f, Col(235, 240, 230, M_EMIT));
        DrawCube(Vector3{ 0.06f, 0.03f, 0.135f }, 0.06f, 0.035f, 0.02f, Col(235, 240, 230, M_EMIT));
        DrawCube(Vector3{ 0, -0.07f, 0.135f }, 0.16f, 0.015f, 0.02f, Col(210, 200, 190, M_EMIT));
    } else {
        DrawCube(Vector3{ -0.06f, 0.03f, 0.135f }, 0.04f, 0.03f, 0.02f, Col(15, 15, 15, M_PLAIN));
        DrawCube(Vector3{ 0.06f, 0.03f, 0.135f }, 0.04f, 0.03f, 0.02f, Col(15, 15, 15, M_PLAIN));
        DrawCube(Vector3{ 0, -0.07f, 0.135f }, 0.07f, 0.012f, 0.02f, Col(90, 40, 40, M_PLAIN));
    }
    rlPopMatrix();
    rlPopMatrix();
}

static const float GSPOT[6][2] = { { 1.8f, -1.6f }, { 2.6f, -1.5f }, { 3.8f, -1.5f }, { 4.7f, -1.7f }, { 4.75f, -2.8f }, { 1.75f, -4.2f } };

static void drawFlat(float t)
{
    // ---------------- structure ----------------
    Color cWall = Col(205, 190, 150, M_PAPER), cWall2 = Col(170, 185, 160, M_PAPER), cWall3 = Col(185, 165, 170, M_PAPER), cTile = Col(190, 205, 195, M_TILE);
    // floors
    DrawCube(Vector3{ 0, -0.05f, -1.0f }, 2.44f, 0.1f, 8.0f, Col(120, 85, 55, M_WOOD));
    DrawCube(Vector3{ 3.2f, -0.05f, -3.0f }, 4.0f, 0.1f, 4.0f, Col(205, 190, 140, M_FLOOR));
    DrawCube(Vector3{ -3.05f, -0.05f, 0.8f }, 3.9f, 0.1f, 4.4f, Col(100, 75, 55, M_WOOD));
    DrawCube(Vector3{ -2.3f, -0.05f, -3.2f }, 2.2f, 0.1f, 3.6f, Col(170, 190, 180, M_TILE));
    // ceiling
    DrawCube(Vector3{ 0.1f, 2.55f, -1.0f }, 10.4f, 0.1f, 8.3f, Col(190, 180, 150, M_CEIL));
    // corridor walls
    wallX(1.2f, -5, -3.5f, cWall2); wallX(1.2f, -2.5f, 3, cWall2); lintelX(1.2f, -3.5f, -2.5f, cWall2);
    wallX(-1.2f, -5, -4, cWall2); wallX(-1.2f, -3.2f, 0.5f, cWall2); wallX(-1.2f, 1.5f, 3, cWall2);
    lintelX(-1.2f, -4, -3.2f, cWall2); lintelX(-1.2f, 0.5f, 1.5f, cWall2);
    wallZ(-5, -1.2f, -0.5f, cWall2); wallZ(-5, 0.5f, 1.2f, cWall2);
    DrawCube(Vector3{ 0, 2.3f, -5.0f }, 1.0f, 0.4f, WT, cWall2);
    wallZ(3, -5, 1.2f, cWall3);
    // kitchen
    wallZ(-5, 1.2f, 5.2f, cWall); wallX(5.2f, -5, -1, cWall); wallZ(-1, 1.2f, 5.2f, cWall);
    // bathroom
    wallZ(-5, -3.4f, -1.2f, cTile); wallX(-3.4f, -5, -1.4f, cTile); wallZ(-1.4f, -5, -1.2f, cWall3);
    DrawCube(Vector3{ -3.33f, 0.6f, -3.2f }, 0.03f, 1.2f, 3.6f, Col(180, 200, 190, M_TILE));
    DrawCube(Vector3{ -2.3f, 0.6f, -4.93f }, 2.2f, 1.2f, 0.03f, Col(180, 200, 190, M_TILE));
    DrawCube(Vector3{ -2.3f, 0.6f, -1.47f }, 2.2f, 1.2f, 0.03f, Col(180, 200, 190, M_TILE));
    // bedroom
    wallX(-5, -1.4f, 3, cWall3);

    // ---------------- corridor ----------------
    DrawCube(Vector3{ 0, 0.012f, 0 }, 0.9f, 0.02f, 3.4f, Col(110, 35, 35, M_PLAIN));
    float shk = doorShake > 0 ? nz() * 0.015f * doorShake * 4.0f : 0.0f;
    B(shk, 1.05f, -4.94f, 1.0f, 2.1f, 0.08f, 75, 80, 85, M_PLAIN);                   // metal door
    B(0, 1.05f, -4.99f, 1.1f, 2.15f, 0.04f, 50, 45, 40, M_WOOD);                      // frame
    B(shk, 1.6f, -4.89f, 0.04f, 0.04f, 0.02f, 5, 5, 5, M_PLAIN);                      // peephole
    B(shk + 0.35f, 1.0f, -4.89f, 0.12f, 0.04f, 0.03f, 180, 170, 60, M_PLAIN);         // lock
    B(-0.95f, 0.2f, -4.6f, 0.4f, 0.4f, 0.6f, 60, 45, 35, M_WOOD);                     // shoe rack
    B(-1.05f, 1.4f, -4.7f, 0.1f, 1.0f, 0.4f, 55, 48, 42, M_PLAIN);                    // coats
    B(1.1f, 1.45f, -4.2f, 0.06f, 0.4f, 0.5f, 15, 15, 15, M_PLAIN);                    // cctv monitor
    B(1.065f, 1.45f, -4.2f, 0.01f, 0.32f, 0.42f, 40, 150, 70, M_EMIT);
    B(0.0f, 2.2f, -0.5f, 0.09f, 0.12f, 0.09f, 200, 255, 200, M_EMIT);                 // bulb
    B(0.0f, 2.4f, -0.5f, 0.01f, 0.2f, 0.01f, 10, 10, 10, M_PLAIN);

    // ---------------- kitchen ----------------
    B(2.5f, 0.45f, -4.65f, 1.4f, 0.9f, 0.6f, 150, 115, 60, M_WOOD);
    B(2.5f, 0.92f, -4.65f, 1.44f, 0.04f, 0.64f, 210, 205, 195, M_PLAIN);
    B(2.15f, 0.935f, -4.65f, 0.5f, 0.02f, 0.4f, 90, 100, 105, M_PLAIN);
    B(2.5f, 1.85f, -4.78f, 1.4f, 0.7f, 0.35f, 160, 120, 65, M_WOOD);
    B(3.6f, 0.45f, -4.65f, 0.6f, 0.9f, 0.6f, 205, 205, 200, M_PLAIN);
    B(3.6f, 0.92f, -4.65f, 0.58f, 0.03f, 0.58f, 25, 25, 25, M_PLAIN);
    B(3.5f, 1.05f, -4.65f, 0.18f, 0.2f, 0.18f, 175, 40, 30, M_PLAIN);                 // kettle
    B(4.6f, 0.9f, -4.6f, 0.7f, 1.8f, 0.7f, 215, 215, 205, M_PLAIN);                   // fridge
    bool fridgeOpen = false;
    for (auto& a : anoms) if (a.type == A_FRIDGE) fridgeOpen = true;
    if (fridgeOpen) {
        B(4.97f, 0.9f, -4.0f, 0.05f, 1.76f, 0.68f, 205, 205, 195, M_PLAIN);
        B(4.6f, 0.9f, -4.24f, 0.6f, 1.6f, 0.03f, 235, 245, 225, M_EMIT);
    } else {
        B(4.6f, 0.9f, -4.24f, 0.68f, 1.76f, 0.05f, 215, 215, 205, M_PLAIN);
        B(4.9f, 1.1f, -4.2f, 0.03f, 0.35f, 0.03f, 90, 90, 90, M_PLAIN);
    }
    // table & chairs
    B(3.2f, 0.76f, -2.5f, 1.3f, 0.06f, 0.8f, 160, 120, 75, M_WOOD);
    for (int i = 0; i < 4; i++) B(3.2f + (i % 2 ? 0.58f : -0.58f), 0.37f, -2.5f + (i / 2 ? 0.33f : -0.33f), 0.06f, 0.74f, 0.06f, 100, 75, 50, M_WOOD);
    B(3.0f, 0.84f, -2.4f, 0.09f, 0.1f, 0.09f, 200, 55, 40, M_PLAIN);
    B(3.5f, 0.92f, -2.6f, 0.2f, 0.28f, 0.08f, 205, 145, 55, M_PLAIN);
    B(3.3f, 0.9f, -2.35f, 0.1f, 0.24f, 0.1f, 230, 230, 235, M_PLAIN);
    const float CH[4][3] = { { 2.9f, -3.45f, -1 }, { 3.5f, -3.45f, -1 }, { 2.9f, -1.55f, 1 }, { 3.5f, -1.55f, 1 } };
    for (int i = 0; i < 4; i++) {
        B(CH[i][0], 0.45f, CH[i][1], 0.42f, 0.05f, 0.42f, 140, 100, 60, M_WOOD);
        B(CH[i][0], 0.7f, CH[i][1] + CH[i][2] * 0.2f, 0.42f, 0.5f, 0.05f, 140, 100, 60, M_WOOD);
        for (int k = 0; k < 4; k++) B(CH[i][0] + (k % 2 ? 0.18f : -0.18f), 0.22f, CH[i][1] + (k / 2 ? 0.18f : -0.18f), 0.04f, 0.44f, 0.04f, 110, 80, 50, M_WOOD);
    }
    // window with rain
    B(5.13f, 1.5f, -3.0f, 0.02f, 0.9f, 1.2f, 25, 35, 65, M_WIN);
    B(5.12f, 1.97f, -3.0f, 0.04f, 0.06f, 1.3f, 210, 205, 195, M_PLAIN); B(5.12f, 1.03f, -3.0f, 0.04f, 0.06f, 1.3f, 210, 205, 195, M_PLAIN);
    B(5.12f, 1.5f, -3.62f, 0.04f, 0.94f, 0.06f, 210, 205, 195, M_PLAIN); B(5.12f, 1.5f, -2.38f, 0.04f, 0.94f, 0.06f, 210, 205, 195, M_PLAIN);
    B(5.12f, 1.5f, -3.0f, 0.04f, 0.94f, 0.04f, 210, 205, 195, M_PLAIN);
    // clock
    B(5.12f, 2.22f, -3.0f, 0.03f, 0.3f, 0.3f, 235, 230, 215, M_PLAIN);
    {
        float mins = fmodf(gameMin, 60.0f), hrs = fmodf(gameMin / 60.0f, 12.0f);
        rlPushMatrix(); rlTranslatef(5.095f, 2.22f, -3.0f); rlRotatef(mins * 6.0f, -1, 0, 0);
        DrawCube(Vector3{ 0, 0.07f, 0 }, 0.012f, 0.14f, 0.012f, Col(10, 10, 10, M_PLAIN)); rlPopMatrix();
        rlPushMatrix(); rlTranslatef(5.095f, 2.22f, -3.0f); rlRotatef(hrs * 30.0f, -1, 0, 0);
        DrawCube(Vector3{ 0, 0.045f, 0 }, 0.014f, 0.09f, 0.014f, Col(10, 10, 10, M_PLAIN)); rlPopMatrix();
    }
    B(3.2f, 2.25f, -3.0f, 0.09f, 0.12f, 0.09f, 255, 235, 160, M_EMIT);                // bulb
    B(3.2f, 2.42f, -3.0f, 0.01f, 0.2f, 0.01f, 10, 10, 10, M_PLAIN);
    // stain
    B(1.9f, 0.016f, -1.7f, 0.7f, 0.01f, 0.5f, 60, 40, 30, M_PLAIN);

    // ---------------- bedroom ----------------
    B(-4.1f, 0.25f, 1.7f, 1.5f, 0.35f, 2.1f, 90, 60, 40, M_WOOD);
    B(-4.1f, 0.5f, 1.7f, 1.4f, 0.15f, 2.0f, 190, 190, 200, M_PLAIN);
    B(-4.1f, 0.62f, 0.85f, 0.6f, 0.1f, 0.35f, 225, 225, 225, M_PLAIN);
    B(-4.1f, 0.6f, 2.2f, 1.4f, 0.1f, 1.1f, 85, 65, 85, M_PLAIN);
    B(-2.4f, 0.74f, -0.95f, 1.5f, 0.05f, 0.7f, 125, 95, 60, M_WOOD);
    for (int i = 0; i < 4; i++) B(-2.4f + (i % 2 ? 0.7f : -0.7f), 0.36f, -0.95f + (i / 2 ? 0.3f : -0.3f), 0.05f, 0.72f, 0.05f, 90, 65, 40, M_WOOD);
    B(-2.4f, 0.8f, -0.9f, 0.4f, 0.03f, 0.28f, 40, 40, 45, M_PLAIN);                   // laptop
    B(-2.4f, 0.95f, -1.05f, 0.4f, 0.28f, 0.02f, 70, 110, 190, M_EMIT);
    B(-2.9f, 0.9f, -1.0f, 0.08f, 0.28f, 0.08f, 30, 30, 30, M_PLAIN);                  // desk lamp
    B(-2.9f, 1.07f, -1.0f, 0.16f, 0.08f, 0.16f, 255, 200, 120, M_EMIT);
    B(-2.4f, 0.45f, -0.3f, 0.4f, 0.05f, 0.4f, 100, 75, 50, M_WOOD);
    B(-2.4f, 0.7f, -0.12f, 0.4f, 0.45f, 0.05f, 100, 75, 50, M_WOOD);
    B(-2.0f, 1.0f, 2.7f, 1.2f, 2.0f, 0.5f, 105, 80, 55, M_WOOD);                      // wardrobe
    B(-4.93f, 1.6f, 0.3f, 0.02f, 0.9f, 1.0f, 20, 28, 55, M_WIN);                      // window
    B(-4.92f, 1.6f, 0.3f, 0.04f, 0.95f, 0.05f, 200, 195, 185, M_PLAIN);
    B(-4.92f, 2.07f, 0.3f, 0.04f, 0.06f, 1.1f, 200, 195, 185, M_PLAIN); B(-4.92f, 1.13f, 0.3f, 0.04f, 0.06f, 1.1f, 200, 195, 185, M_PLAIN);

    // ---------------- bathroom ----------------
    B(-3.0f, 0.25f, -4.6f, 0.4f, 0.5f, 0.55f, 232, 232, 226, M_PLAIN);
    B(-3.0f, 0.65f, -4.85f, 0.4f, 0.4f, 0.2f, 228, 228, 222, M_PLAIN);
    B(-1.7f, 0.4f, -4.75f, 0.2f, 0.8f, 0.25f, 228, 228, 222, M_PLAIN);
    B(-1.7f, 0.85f, -4.75f, 0.55f, 0.1f, 0.4f, 235, 235, 230, M_PLAIN);
    B(-1.7f, 1.5f, -4.93f, 0.5f, 0.7f, 0.02f, 120, 140, 150, M_PLAIN);
    B(-2.5f, 0.3f, -1.95f, 1.6f, 0.6f, 0.8f, 225, 225, 220, M_PLAIN);
    B(-2.5f, 0.61f, -1.95f, 1.4f, 0.02f, 0.6f, 35, 55, 45, M_PLAIN);
    B(-2.3f, 2.2f, -3.2f, 0.09f, 0.12f, 0.09f, 210, 235, 255, M_EMIT);
    B(-2.3f, 2.4f, -3.2f, 0.01f, 0.2f, 0.01f, 10, 10, 10, M_PLAIN);

    // ---------------- guests ----------------
    for (auto& g : inside) drawPerson(GSPOT[g.spot % 6][0], GSPOT[g.spot % 6][1], 3.2f, -2.5f, g, t);

    // ---------------- anomalies ----------------
    for (auto& a : anoms) {
        if (a.room >= 4) continue;
        if (a.type == A_SHADOW) {
            float jx = nz() * 0.012f;
            B(a.x + jx, 1.0f, a.z, 0.5f, 2.0f, 0.25f, 4, 4, 6, M_PLAIN);
            B(a.x + jx, 1.9f, a.z, 0.28f, 0.28f, 0.26f, 4, 4, 6, M_PLAIN);
            float fx = a.room == R_KIT ? 0.0f : 0.0f; (void)fx;
            B(a.x - 0.06f + jx, 1.92f, a.z + 0.14f, 0.05f, 0.03f, 0.02f, 255, 20, 20, M_EMIT);
            B(a.x + 0.06f + jx, 1.92f, a.z + 0.14f, 0.05f, 0.03f, 0.02f, 255, 20, 20, M_EMIT);
            B(a.x - 0.06f + jx, 1.92f, a.z - 0.14f, 0.05f, 0.03f, 0.02f, 255, 20, 20, M_EMIT);
            B(a.x + 0.06f + jx, 1.92f, a.z - 0.14f, 0.05f, 0.03f, 0.02f, 255, 20, 20, M_EMIT);
        } else if (a.type == A_HAND) {
            if (a.orient == 0) {
                B(a.x, 1.3f, a.z, 0.02f, 0.2f, 0.18f, 140, 12, 12, M_PLAIN);
                for (int k = 0; k < 4; k++) B(a.x, 1.46f + 0.02f * (k % 2), a.z - 0.07f + k * 0.047f, 0.02f, 0.12f, 0.025f, 140, 12, 12, M_PLAIN);
                B(a.x, 1.1f, a.z, 0.02f, 0.25f, 0.06f, 120, 10, 10, M_PLAIN);
            } else {
                B(a.x, 1.3f, a.z, 0.18f, 0.2f, 0.02f, 140, 12, 12, M_PLAIN);
                for (int k = 0; k < 4; k++) B(a.x - 0.07f + k * 0.047f, 1.46f + 0.02f * (k % 2), a.z, 0.025f, 0.12f, 0.02f, 140, 12, 12, M_PLAIN);
                B(a.x, 1.1f, a.z, 0.06f, 0.25f, 0.02f, 120, 10, 10, M_PLAIN);
            }
        }
    }
}

// ---------------------------------------------------------------------------
//  Stairwell, street, shop
// ---------------------------------------------------------------------------
static float hsh(float a, float b) { float v = sinf(a * 127.1f + b * 311.7f) * 43758.5453f; return v - floorf(v); }

static void facade(int axis, float plane, float a1, float a2, float h, float dir, int seed)
{
    for (float u = a1 + 1.5f; u < a2 - 1.0f; u += 3.0f)
        for (float y = 3.0f; y < h - 1.0f; y += 3.2f) {
            float r = hsh(u + seed, y * 1.7f + seed);
            bool lit = r < 0.14f;
            Color c = lit ? Col(255, 205, 115, M_EMIT) : Col(10, 13, 20, M_PLAIN);
            if (r < 0.03f) c = Col(255, 70, 50, M_EMIT);
            float d = plane + dir * 0.03f;
            if (axis == 0) DrawCube(Vector3{ d, y, u }, 0.06f, 1.5f, 1.2f, c);
            else DrawCube(Vector3{ u, y, d }, 1.2f, 1.5f, 0.06f, c);
        }
}

static void drawCar(float x, float z, int yawDeg, int col, bool lights)
{
    Color c = CAR_COL[col % 5];
    rlPushMatrix(); rlTranslatef(x, 0, z); rlRotatef((float)yawDeg, 0, 1, 0);
    DrawCube(Vector3{ 0, 0.55f, 0 }, 4.2f, 0.7f, 1.8f, Col(c.r, c.g, c.b, M_PLAIN));
    DrawCube(Vector3{ -0.2f, 1.1f, 0 }, 2.2f, 0.5f, 1.62f, Col(18, 22, 28, M_PLAIN));
    DrawCube(Vector3{ -0.2f, 1.4f, 0 }, 2.0f, 0.12f, 1.5f, Col(c.r * 3 / 4, c.g * 3 / 4, c.b * 3 / 4, M_PLAIN));
    DrawCube(Vector3{ -0.2f, 1.47f, 0 }, 2.0f, 0.05f, 1.5f, Col(225, 230, 240, 212));
    DrawCube(Vector3{ 1.4f, 0.93f, 0 }, 1.3f, 0.05f, 1.7f, Col(225, 230, 240, 212));
    for (int i = 0; i < 4; i++) DrawCube(Vector3{ (i % 2) ? 1.3f : -1.3f, 0.33f, (i / 2) ? 0.9f : -0.9f }, 0.7f, 0.66f, 0.25f, Col(12, 12, 14, M_PLAIN));
    Color hl = lights ? Col(255, 245, 200, M_EMIT) : Col(90, 90, 85, M_PLAIN);
    DrawCube(Vector3{ 2.12f, 0.65f, 0.6f }, 0.05f, 0.15f, 0.3f, hl);
    DrawCube(Vector3{ 2.12f, 0.65f, -0.6f }, 0.05f, 0.15f, 0.3f, hl);
    DrawCube(Vector3{ -2.12f, 0.65f, 0.6f }, 0.05f, 0.14f, 0.3f, lights ? Col(255, 20, 20, M_EMIT) : Col(70, 20, 20, M_PLAIN));
    DrawCube(Vector3{ -2.12f, 0.65f, -0.6f }, 0.05f, 0.14f, 0.3f, lights ? Col(255, 20, 20, M_EMIT) : Col(70, 20, 20, M_PLAIN));
    rlPopMatrix();
}

static void drawAnomStreet(const Anom& a, float t)
{
    if (a.type == A_SHADOW) {
        float jx = nz() * 0.015f;
        B(a.x + jx, 1.25f, a.z, 0.55f, 2.5f, 0.28f, 4, 4, 6, M_PLAIN);
        B(a.x + jx, 2.6f, a.z, 0.3f, 0.3f, 0.28f, 4, 4, 6, M_PLAIN);
        for (int e = 0; e < 2; e++) {
            B(a.x + (e ? 0.07f : -0.07f) + jx, 2.62f, a.z + 0.15f, 0.05f, 0.03f, 0.02f, 255, 20, 20, M_EMIT);
            B(a.x + (e ? 0.07f : -0.07f) + jx, 2.62f, a.z - 0.15f, 0.05f, 0.03f, 0.02f, 255, 20, 20, M_EMIT);
        }
    } else if (a.type == A_HAND) {
        B(a.x, 1.3f, a.z, 0.18f, 0.2f, 0.02f, 150, 12, 12, M_PLAIN);
        for (int k = 0; k < 4; k++) B(a.x - 0.07f + k * 0.047f, 1.46f + 0.02f * (k % 2), a.z, 0.025f, 0.12f, 0.02f, 150, 12, 12, M_PLAIN);
        B(a.x, 1.1f, a.z, 0.06f, 0.25f, 0.02f, 120, 10, 10, M_PLAIN);
        B(a.x + 0.1f, 0.6f, a.z, 0.04f, 0.9f, 0.02f, 110, 8, 8, M_PLAIN);
    } else if (a.type == A_CAR) {
        bool on = sinf(t * 3.0f) > -0.2f;
        drawCar(a.x, a.z, 0, 1, on);
    }
}

static void drawPortal(float x, float z, int orient, float t, int r, int g, int b, float h, float hw)
{
    float pu = 0.7f + 0.3f * sinf(t * 3.0f);
    int pr = (int)(r * pu), pg = (int)(g * pu), pb = (int)(b * pu);
    if (orient == 0) {
        B(x - hw - 0.1f, h / 2, z, 0.2f, h, 0.3f, 70, 66, 76, M_STONE); B(x + hw + 0.1f, h / 2, z, 0.2f, h, 0.3f, 70, 66, 76, M_STONE);
        B(x, h + 0.1f, z, 2 * hw + 0.4f, 0.2f, 0.3f, 70, 66, 76, M_STONE);
        B(x, h / 2, z, 2 * hw, h, 0.05f, pr, pg, pb, M_EMIT);
    } else {
        B(x, h / 2, z - hw - 0.1f, 0.3f, h, 0.2f, 70, 66, 76, M_STONE); B(x, h / 2, z + hw + 0.1f, 0.3f, h, 0.2f, 70, 66, 76, M_STONE);
        B(x, h + 0.1f, z, 0.3f, 0.2f, 2 * hw + 0.4f, 70, 66, 76, M_STONE);
        B(x, h / 2, z, 0.05f, h, 2 * hw, pr, pg, pb, M_EMIT);
    }
}

static void drawSky(float t, int sr, int sg, int sb)
{
    B(pos.x + 40, pos.y + 70, pos.z + 30, 7, 7, 7, sr, sg, sb, M_EMIT);
    for (int i = 0; i < 9; i++) {
        float bx = fmodf(hsh((float)i, 1.0f) * 140.0f + t * 0.8f, 140.0f) - 70.0f;
        B(pos.x + bx, 48 + hsh((float)i, 3.0f) * 10, pos.z + (hsh((float)i, 2.0f) - 0.5f) * 140, 20, 2.5f, 10, 250, 250, 255, M_PLAIN);
    }
}

static void drawNpcs(float t)
{
    for (auto& n : npcs) {
        float sc = n.sc > 0 ? n.sc : 1.0f;
        if (fabsf(n.x - pos.x) > 75 || fabsf(n.z - pos.z) > 75) continue;
        if (n.dead) { B(n.x, 0.12f * sc, n.z, 1.7f * sc, 0.24f * sc, 0.5f * sc, 60, 60, 66, M_PLAIN); continue; }
        Guest g; g.skin = n.skin; g.hair = n.hair; g.shirt = n.shirt; g.spot = (int)(n.x * 7);
        if (n.hostile) { g.mutant = true; g.tell = 1.0f; drawPerson(n.x, n.z, pos.x, pos.z, g, t, (n.kind == 1 || n.kind == 4) ? sc : (n.kind >= 2 ? 1.0f : 1.1f), true); }
        else { if (n.disguised) { g.mutant = true; g.tell = 0.4f; } drawPerson(n.x, n.z, n.x + sinf(n.face), n.z + cosf(n.face), g, t); }
    }
}

static void drawCars2(Loc l);
static void drawPicks(float t);
static void drawTree(float x, float z, float s2)
{
    B(x, 1.5f * s2, z, 0.5f * s2, 3.0f * s2, 0.5f * s2, 92, 62, 40, M_WOOD);
    B(x, 3.6f * s2, z, 2.6f * s2, 1.8f * s2, 2.6f * s2, 50, 125, 48, M_HEDGE);
    B(x, 5.0f * s2, z, 1.6f * s2, 1.4f * s2, 1.6f * s2, 66, 145, 58, M_HEDGE);
}

static void fenceLine(float x1, float z1, float x2, float z2)
{
    float dx = x2 - x1, dz = z2 - z1, L = sqrtf(dx * dx + dz * dz); int n = (int)(L / 1.2f) + 1;
    for (int i = 0; i <= n; i++) { float u = (float)i / n; B(x1 + dx * u, 0.55f, z1 + dz * u, 0.14f, 1.1f, 0.14f, 120, 85, 50, M_WOOD); }
    for (int k = 0; k < 2; k++) {
        float y = 0.45f + 0.4f * k;
        if (fabsf(dx) > fabsf(dz)) B((x1 + x2) / 2, y, z1, L + 0.1f, 0.08f, 0.06f, 130, 95, 55, M_WOOD);
        else B(x1, y, (z1 + z2) / 2, 0.06f, 0.08f, L + 0.1f, 130, 95, 55, M_WOOD);
    }
}

static void drawSheep(const Sheep& sh, float t, int i)
{
    float h = hillH(sh.x, sh.z), b = sinf(t * 2 + i) * 0.03f;
    B(sh.x, h + 0.65f + b, sh.z, 0.9f, 0.6f, 0.7f, 235, 235, 225, M_PLAIN);
    B(sh.x, h + 0.97f + b, sh.z, 0.7f, 0.2f, 0.6f, 245, 245, 240, M_PLAIN);
    B(sh.x + 0.55f, h + 0.75f + b, sh.z, 0.3f, 0.3f, 0.3f, 45, 40, 38, M_PLAIN);
    for (int k = 0; k < 4; k++) B(sh.x + (k % 2 ? 0.3f : -0.3f), h + 0.2f, sh.z + (k / 2 ? 0.25f : -0.25f), 0.1f, 0.4f, 0.1f, 45, 40, 38, M_PLAIN);
    if (sh.follow) B(sh.x, h + 1.3f, sh.z, 0.12f, 0.12f, 0.12f, 255, 230, 90, M_EMIT);
}

static void drawFarm(float t)
{
    DrawCube(Vector3{ 250, -0.5f, 0 }, 130, 1.0f, 150, Col(60, 150, 50, M_GRASS));
    const float S[5] = { 20, 17, 14, 11, 8 };
    for (int k = 0; k < 5; k++) { float top = 0.5f * (k + 1); DrawCube(Vector3{ 250, top / 2, 0 }, 2 * S[k], top, 2 * S[k], Col(62 + k * 6, 152 + k * 3, 52, M_GRASS)); }
    // house on the hill
    float y0 = 2.5f;
    B(246, y0 + 1.2f, 0, 6, 2.4f, 6, 215, 185, 145, M_WOOD);
    B(246, y0 + 2.55f, 0, 7, 0.3f, 7, 150, 50, 40, M_PLAIN); B(246, y0 + 2.95f, 0, 5.2f, 0.5f, 5.2f, 150, 50, 40, M_PLAIN); B(246, y0 + 3.4f, 0, 3, 0.4f, 3, 140, 45, 38, M_PLAIN);
    B(246, y0 + 0.9f, 3.03f, 1.0f, 1.8f, 0.06f, 90, 55, 30, M_WOOD);
    B(244.2f, y0 + 1.5f, 3.03f, 0.8f, 0.7f, 0.06f, 200, 230, 255, M_EMIT); B(247.8f, y0 + 1.5f, 3.03f, 0.8f, 0.7f, 0.06f, 200, 230, 255, M_EMIT);
    B(248, y0 + 3.4f, -1.5f, 0.7f, 1.4f, 0.7f, 130, 60, 50, M_PLAIN);
    // garden
    for (int i = 0; i < 6; i++) {
        B(PLOTX[i], y0 + 0.1f, PLOTZ[i], 2.0f, 0.2f, 2.0f, 90, 60, 35, M_DIRT);
        if (plots[i].state == 1) B(PLOTX[i], y0 + 0.3f, PLOTZ[i], 0.2f, 0.2f, 0.2f, 70, 170, 60, M_PLAIN);
        if (plots[i].state == 2) { for (int k = 0; k < 3; k++) { B(PLOTX[i] - 0.5f + k * 0.5f, y0 + 0.35f, PLOTZ[i], 0.2f, 0.3f, 0.2f, 70, 170, 60, M_PLAIN); B(PLOTX[i] - 0.5f + k * 0.5f, y0 + 0.2f, PLOTZ[i], 0.14f, 0.2f, 0.14f, 240, 120, 30, M_PLAIN); } }
    }
    // pen
    fenceLine(236, 22, 240, 22); fenceLine(244, 22, 248, 22); fenceLine(236, 22, 236, 32); fenceLine(248, 22, 248, 32); fenceLine(236, 32, 248, 32);
    for (int i = 0; i < 14; i++) drawTree(FTREE[i][0], FTREE[i][1], 1.0f + hsh((float)i, 4) * 0.5f);
    for (int i = 0; i < 40; i++) {
        float x = pos.x + (hsh((float)i, 7) - 0.5f) * 40, z = pos.z + (hsh((float)i, 8) - 0.5f) * 40;
        if (fabsf(x - 250) < 21 && fabsf(z) < 21) continue;
        int c = i % 3; B(x, 0.12f, z, 0.12f, 0.24f, 0.12f, c == 0 ? 250 : (c == 1 ? 240 : 255), c == 0 ? 220 : (c == 1 ? 90 : 255), c == 2 ? 255 : 90, M_PLAIN);
    }
    for (int i = 0; i < 5; i++) drawSheep(sheep[i], t, i);
    drawPortal(232, 36, 0, t, 70, 130, 255, 2.4f, 0.8f);
    drawCars2(L_FARM); drawPicks(t);
    drawSky(t, 255, 245, 190);
}

static void drawHouse(float t)
{
    Color w = Col(205, 180, 140, M_PAPER);
    DrawCube(Vector3{ 284, -0.05f, 0 }, 8, 0.1f, 6, Col(130, 95, 60, M_WOOD));
    DrawCube(Vector3{ 284, 2.55f, 0 }, 8.2f, 0.1f, 6.2f, Col(120, 90, 60, M_WOOD));
    wallX(280, -3, 3, w); wallX(288, -3, 3, w); wallZ(-3, 280, 288, w); wallZ(3, 280, 288, w);
    B(284, 0.015f, 1.5f, 2.5f, 0.03f, 1.8f, 150, 40, 40, M_PLAIN);
    B(284, 0.75f, -0.5f, 3.0f, 0.1f, 1.4f, 140, 100, 60, M_WOOD);
    for (int i = 0; i < 4; i++) B(282.7f + (i % 2) * 2.6f, 0.37f, -1.0f + (i / 2) * 1.0f, 0.1f, 0.74f, 0.1f, 100, 70, 40, M_WOOD);
    B(284, 0.82f, -0.5f, 0.4f, 0.02f, 0.3f, 240, 235, 210, M_PLAIN);
    B(281, 0.3f, 1.9f, 2.0f, 0.5f, 2.2f, 100, 70, 45, M_WOOD); B(281, 0.6f, 1.9f, 1.9f, 0.15f, 2.1f, 200, 200, 210, M_PLAIN);
    B(287.3f, 0.5f, -2.3f, 1.4f, 1.0f, 1.4f, 25, 25, 28, M_PLAIN); B(286.6f, 0.4f, -2.3f, 0.05f, 0.3f, 0.4f, 255, 140, 40, M_EMIT);
    B(287.9f, 1.5f, 0.8f, 0.04f, 0.9f, 1.2f, 170, 210, 255, M_EMIT);
    for (int i = 0; i < 5; i++) B(284 + i * 0.5f - 1.0f, 1.6f, 2.85f, 0.2f, 0.3f, 0.2f, 200 - i * 20, 120 + i * 20, 60, M_PLAIN);
    B(284, 1.1f, 2.94f, 1.0f, 2.2f, 0.08f, 90, 55, 30, M_WOOD);
    drawPicks(t);
    B(284, 1.1f, -2.94f, 1.0f, 2.2f, 0.08f, 60, 45, 35, M_WOOD);
    if (!hasKey) B(284, 1.1f, -2.88f, 1.1f, 0.1f, 0.05f, 80, 80, 85, M_PLAIN);
    else B(284.4f, 0.86f, -0.5f, 0.15f, 0.04f, 0.06f, 255, 215, 60, M_EMIT);
}

static void drawBase(float t)
{
    Color w = Col(120, 115, 110, M_STONE);
    DrawCube(Vector3{ 303, -0.05f, 0 }, 6, 0.1f, 6, Col(100, 96, 92, M_STONE));
    DrawCube(Vector3{ 303, 2.55f, 0 }, 6.2f, 0.1f, 6.2f, Col(80, 76, 72, M_STONE));
    wallX(300, -3, 3, w); wallX(306, -3, 3, w); wallZ(-3, 300, 306, w); wallZ(3, 300, 306, w);
    B(301, 0.5f, -1.5f, 1.0f, 1.0f, 1.0f, 110, 80, 50, M_WOOD); B(301.2f, 1.3f, -1.5f, 0.8f, 0.6f, 0.8f, 100, 72, 45, M_WOOD);
    B(305.2f, 0.5f, 1.0f, 0.8f, 1.0f, 0.8f, 90, 60, 35, M_WOOD); B(305.2f, 0.5f, -0.2f, 0.8f, 1.0f, 0.8f, 90, 60, 35, M_WOOD);
    for (int k = 0; k < 5; k++) B(303, 0.2f + 0.4f * k, 2.9f - 0.5f * k * 0.0f - 0.0f, 1.4f, 0.1f, 0.05f, 90, 90, 90, M_PLAIN);
    B(303, 2.3f, 0.5f, 0.1f, 0.3f, 0.1f, 10, 10, 10, M_PLAIN); B(303, 2.2f, 0.5f, 0.2f, 0.1f, 0.2f, 255, 200, 120, M_EMIT);
    drawPortal(303, -2.88f, 0, t, 170, 80, 255, 2.4f, 0.8f);
}

static void drawForest(float t)
{
    DrawCube(Vector3{ 380, -0.5f, 0 }, 120, 1.0f, 120, Col(48, 120, 45, M_GRASS));
    for (int i = 0; i < NTREE; i++) if (fabsf(TREE[i][0] - pos.x) < 75 && fabsf(TREE[i][1] - pos.z) < 75) drawTree(TREE[i][0], TREE[i][1], TREE[i][2]);
    for (int i = 0; i < 30; i++) {
        float x = 336 + hsh((float)i, 11) * 88, z = -50 + hsh((float)i, 12) * 100;
        B(x, 0.4f, z, 1.2f + hsh((float)i, 13), 0.8f, 1.2f, 110, 108, 105, M_STONE);
    }
    for (int i = 0; i < 24; i++) { float x = 336 + hsh((float)i, 21) * 88, z = -50 + hsh((float)i, 22) * 100; B(x, 0.3f, z, 0.1f, 0.6f, 0.1f, 220, 60, 60, M_PLAIN); B(x, 0.62f, z, 0.35f, 0.15f, 0.35f, 230, 60, 60, M_PLAIN); }
    drawCars2(L_FOREST); drawPicks(t);
    drawPortal(330, 0, 1, t, 170, 80, 255, 2.4f, 0.8f);
    drawPortal(428, 0, 1, t, 255, 170, 80, 3.4f, 1.1f);
    drawNpcs(t);
    drawSky(t, 255, 225, 170);
}

static void drawMaze(float t)
{
    DrawCube(Vector3{ 444, -0.5f, 0 }, 110, 1.0f, 90, Col(72, 128, 70, M_GRASS));
    for (auto& r : mazeWalls) {
        float cx = (r.x1 + r.x2) / 2, cz = (r.z1 + r.z2) / 2;
        if (fabsf(cx - pos.x) > 48 || fabsf(cz - pos.z) > 48) continue;
        B(cx, 1.4f, cz, r.x2 - r.x1, 2.8f, r.z2 - r.z1, 36, 112, 42, M_HEDGE);
    }
    drawPortal(421, 0, 1, t, 255, 170, 80, 2.8f, 0.9f);
    // castle front
    B(480, 7, 0, 20, 14, 46, 118, 112, 124, M_STONE);
    for (int k = -1; k <= 1; k += 2) { B(474, 10, k * 22.0f, 7, 20, 7, 108, 102, 116, M_STONE); B(474, 21, k * 22.0f, 8, 2.5f, 8, 70, 40, 90, M_PLAIN); }
    B(469.9f, 2.0f, 0, 0.2f, 4.0f, 3.0f, 70, 45, 30, M_WOOD); B(469.85f, 4.3f, 0, 0.3f, 0.7f, 3.8f, 100, 96, 108, M_STONE);
    for (int k = -1; k <= 1; k += 2) { B(469.7f, 2.6f, k * 2.4f, 0.1f, 0.35f, 0.2f, 255, 160, 50, M_EMIT); }
    drawCars2(L_MAZE); drawPicks(t);
    drawNpcs(t);
    drawSky(t, 255, 160, 170);
}

static void drawCastle(float t)
{
    Color w = Col(120, 115, 126, M_STONE);
    DrawCube(Vector3{ 490, -0.05f, 0 }, 20, 0.1f, 20, Col(105, 100, 112, M_STONE));
    DrawCube(Vector3{ 490, 4.55f, 0 }, 20.4f, 0.1f, 20.4f, Col(70, 66, 76, M_STONE));
    DrawCube(Vector3{ 480, 2.3f, 0 }, WT, 4.6f, 20, w); DrawCube(Vector3{ 500, 2.3f, 0 }, WT, 4.6f, 20, w);
    DrawCube(Vector3{ 490, 2.3f, -10 }, 20, 4.6f, WT, w); DrawCube(Vector3{ 490, 2.3f, 10 }, 20, 4.6f, WT, w);
    B(490, 0.02f, 0, 3, 0.04f, 20, 150, 20, 30, M_PLAIN);
    for (int i = 0; i < 4; i++) B(CASTLE_COL[i].x1 + 0.6f, 2.3f, CASTLE_COL[i].z1 + 0.6f, 1.2f, 4.6f, 1.2f, 135, 130, 142, M_STONE);
    for (int i = 0; i < 6; i++) { B(TORCH[i].x, 1.6f, TORCH[i].z, 0.1f, 0.5f, 0.1f, 50, 40, 30, M_PLAIN); B(TORCH[i].x, 1.95f + 0.04f * sinf(t * 12.0f + i), TORCH[i].z, 0.22f, 0.3f, 0.22f, 255, 150, 40, M_EMIT); }
    B(496, 0.6f, -7.5f, 1.6f, 1.2f, 1.4f, 110, 40, 40, M_PLAIN); B(496, 1.7f, -8.0f, 1.6f, 1.6f, 0.3f, 110, 40, 40, M_PLAIN);
    for (int k = 0; k < 2; k++) { B(482, 0.9f, -7 + k * 14.0f, 0.5f, 1.8f, 0.5f, 90, 92, 100, M_PLAIN); B(482, 1.95f, -7 + k * 14.0f, 0.4f, 0.4f, 0.4f, 90, 92, 100, M_PLAIN); }
    B(490, 1.1f, 9.94f, 2.0f, 2.2f, 0.1f, 70, 45, 30, M_WOOD);
    drawCars2(L_CASTLE); drawPicks(t);
    drawPortal(490, -9.88f, 0, t, 255, 90, 60, 2.6f, 0.9f);
}

static void drawCars2(Loc l)
{
    for (auto& c : CARS2) if (c.loc == l) drawCar(c.x, c.z, c.yaw, c.col, false);
}

static void drawPicks(float t)
{
    for (auto& pk : picks) {
        if (pk.taken || pk.loc != loc) continue;
        float by = 0.55f + 0.12f * sinf(t * 3.0f + pk.x);
        rlPushMatrix(); rlTranslatef(pk.x, by, pk.z); rlRotatef(t * 80.0f, 0, 1, 0);
        if (pk.type == 0) { DrawCube(Vector3{ 0, 0, 0 }, 0.9f, 0.18f, 0.28f, Col(60, 66, 80, M_PLAIN)); DrawCube(Vector3{ 0, 0.12f, 0 }, 0.6f, 0.06f, 0.2f, Col(120, 200, 255, M_EMIT)); }
        else if (pk.type == 1) { DrawCube(Vector3{ 0, 0, 0 }, 0.5f, 0.3f, 0.35f, Col(90, 80, 40, M_PLAIN)); DrawCube(Vector3{ 0, 0.17f, 0 }, 0.4f, 0.05f, 0.25f, Col(255, 220, 90, M_EMIT)); }
        else if (pk.type == 2) { DrawCube(Vector3{ 0, 0, 0 }, 0.45f, 0.3f, 0.35f, Col(235, 235, 235, M_PLAIN)); DrawCube(Vector3{ 0, 0.17f, 0 }, 0.3f, 0.04f, 0.08f, Col(255, 40, 40, M_EMIT)); DrawCube(Vector3{ 0, 0.17f, 0 }, 0.08f, 0.04f, 0.3f, Col(255, 40, 40, M_EMIT)); }
        else DrawCube(Vector3{ 0, 0, 0 }, 0.3f, 0.3f, 0.3f, Col(90, 255, 120, M_EMIT));
        rlPopMatrix();
        DrawCube(Vector3{ pk.x, 0.015f, pk.z }, 0.9f, 0.02f, 0.9f, Col(255, 255, 200, M_EMIT));
    }
}

static void drawRealm(float t)
{
    const Theme& th = THEMES[realmIdx % 7];
    DrawCube(Vector3{ RX0 + 130, -0.5f, 0 }, 340, 1.0f, 150, Col(th.ground.r, th.ground.g, th.ground.b, th.gmat));
    if (!(th.flags & (F_SNOW | F_GRAVE)))
        for (int k = 0; k < 26; k++) { float x = RX0 + 5 + k * 10.0f; if (fabsf(x - pos.x) < 70) B(x, 0.013f, 0, 3, 0.02f, 0.25f, 200, 180, 60, M_PLAIN); }
    // buildings / graves
    for (auto& b : rblds) {
        if (fabsf(b.x - pos.x) > 80) continue;
        Color c = th.bld;
        rlPushMatrix(); rlTranslatef(b.x, 0, b.z); rlRotatef(b.lean, 1, 0, 0);
        DrawCube(Vector3{ 0, b.h / 2, 0 }, b.w, b.h, b.d, Col(c.r, c.g, c.b, (th.flags & F_GRAVE) ? M_STONE : M_PLAIN));
        if (!(th.flags & F_GRAVE) && b.h > 6) {
            float face = b.z > 0 ? -1.0f : 1.0f;
            for (float u = -b.w / 2 + 1.5f; u < b.w / 2 - 0.5f; u += 3.0f)
                for (float y = 3.0f; y < fminf(b.h - 1.0f, 22.0f); y += 3.2f) {
                    float r = hsh(u + b.x * 0.37f, y * 1.7f);
                    if (r > 0.22f) continue;
                    Color wc = (th.flags & F_NEON) ? (r < 0.11f ? Col(255, 60, 200, M_EMIT) : Col(60, 230, 255, M_EMIT)) : Col(255, 205, 115, M_EMIT);
                    DrawCube(Vector3{ u, y, face * (b.d / 2 + 0.03f) }, 1.2f, 1.5f, 0.06f, wc);
                }
            if (th.flags & F_FIRE) DrawCube(Vector3{ 0.0f, b.h + 0.8f, 0 }, 2.0f, 1.6f, 2.0f, Col(255, 120 + (int)(60 * hsh(t * 3.0f, b.x)), 30, M_EMIT));
            if (th.flags & F_NEON) DrawCube(Vector3{ 0, b.h - 1.0f, face * (b.d / 2 + 0.05f) }, b.w * 0.8f, 0.3f, 0.1f, Col(255, 60, 200, M_EMIT));
        }
        rlPopMatrix();
    }
    for (auto& c : rcars) if (fabsf(c.x - pos.x) < 80) drawCar(c.x, c.z, c.yaw, c.col, false);
    for (auto& l2 : rlamps) if (fabsf(l2.x - pos.x) < 80) {
        B(l2.x, 2.2f, l2.z, 0.14f, 4.4f, 0.14f, 40, 40, 45, M_PLAIN);
        B(l2.x, 4.3f, l2.z, 0.4f, 0.14f, 0.4f, (int)(fminf(255.0f, th.lamp.x * 70)), (int)(fminf(255.0f, th.lamp.y * 70)), (int)(fminf(255.0f, th.lamp.z * 70)), M_EMIT);
    }
    // Little-Nightmares-like set pieces
    if (th.flags & F_TOWER) {
        float tx = pos.x + 130 - (pos.x - RX0) * 0.25f;
        B(tx, 70, 0, 14, 140, 14, 20, 30, 45, M_PLAIN);
        B(tx, 141, 0, 2, 5, 2, 255, 230, 160, M_EMIT);
        rlPushMatrix(); rlTranslatef(tx, 140, 0); rlRotatef(t * 9.0f, 0, 1, 0);
        DrawCube(Vector3{ 0, 0, 0 }, 260, 1.2f, 1.2f, Col(190, 215, 255, M_EMIT)); rlPopMatrix();
    }
    if (th.flags & F_SIL) {
        B(RX0 + 128, 0.5f, -17.4f, 14, 1.0f, 3, 30, 40, 52, M_PLAIN);
        for (int i = 0; i < 6; i++) {
            float x = RX0 + 123 + i * 2.1f; float a = atan2f(pos.x - x, pos.z + 17.4f) * RAD2DEG;
            rlPushMatrix(); rlTranslatef(x, 1.0f, -17.4f); rlRotatef(a, 0, 1, 0);
            DrawCube(Vector3{ 0, 0.95f, 0 }, 0.42f, 1.9f, 0.26f, Col(6, 8, 12, M_PLAIN)); DrawCube(Vector3{ 0, 2.2f, 0 }, 0.5f, 0.58f, 0.42f, Col(6, 8, 12, M_PLAIN));
            rlPopMatrix();
        }
    }
    if (th.flags & F_GRAVE) { B(RX0 + 255, 1.2f, 0, 0.6f, 2.4f, 0.6f, 90, 90, 100, M_STONE); B(RX0 + 255, 1.8f, 0, 0.6f, 0.4f, 1.8f, 90, 90, 100, M_STONE); }
    drawPicks(t);
    drawPortal(RX0 + 1.5f, 0, 1, t, 160, 110, 255, 2.6f, 0.9f);
    drawPortal(RX0 + 258.0f, 0, 1, t, 255, 205, 100, 3.2f, 1.1f);
    drawNpcs(t);
    for (auto& f : flakes) {
        if (th.flags & F_RAIN) DrawCube(Vector3{ f.x, f.y, f.z }, 0.02f, 0.55f, 0.02f, Col(150, 175, 215, M_EMIT));
        else DrawCube(Vector3{ f.x, f.y, f.z }, 0.05f, 0.05f, 0.05f, (th.flags & F_SNOW) ? Col(235, 240, 255, M_EMIT) : Col(140, 140, 130, M_EMIT));
    }
    if (th.sun.x > 0) drawSky(t, (int)(th.sun.x * 255), (int)(th.sun.y * 255), (int)(th.sun.z * 255));
}

static void drawAnimal(const McMob& m, float t)
{
    bool pig = m.type == 1; Color c = pig ? Col(240, 160, 170) : Col(238, 238, 230);
    rlPushMatrix(); rlTranslatef(m.x, m.y, m.z); rlRotatef(m.face * RAD2DEG, 0, 1, 0);
    float b = sinf(t * 3 + m.x) * 0.02f;
    DrawCube(Vector3{ 0, 0.55f + b, 0 }, 0.55f, 0.55f, 0.95f, Col(c.r, c.g, c.b, M_PLAIN));
    DrawCube(Vector3{ 0, 0.65f + b, 0.6f }, 0.4f, 0.4f, 0.4f, pig ? Col(245, 170, 180, M_PLAIN) : Col(70, 62, 58, M_PLAIN));
    for (int k = 0; k < 4; k++) DrawCube(Vector3{ (k % 2 ? 0.2f : -0.2f), 0.2f, (k / 2 ? 0.3f : -0.3f) }, 0.14f, 0.4f, 0.14f, pig ? Col(225, 140, 150, M_PLAIN) : Col(70, 62, 58, M_PLAIN));
    rlPopMatrix();
}

static void drawMC(float t)
{
    float a = mcT * 6.2832f, sy = sinf(a), dl = mcDaylight();
    if (sy > -0.15f) B(pos.x + cosf(a) * 95, pos.y + sy * 95, pos.z + 25, 9, 9, 9, 255, 240, 170, M_EMIT);
    if (sy < 0.15f) B(pos.x - cosf(a) * 95, pos.y - sy * 95, pos.z + 25, 7, 7, 7, 220, 230, 255, M_EMIT);
    if (dl < 0.2f) for (int i = 0; i < 80; i++) {
        float ax = hsh((float)i, 1.0f) * 6.283f, ay = 0.15f + hsh((float)i, 2.0f) * 0.85f;
        B(pos.x + cosf(ax) * 110 * (1 - ay * 0.4f), pos.y + ay * 110, pos.z + sinf(ax) * 110 * (1 - ay * 0.4f), 0.7f, 0.7f, 0.7f, 255, 255, 240, M_EMIT);
    }
    for (int i = 0; i < 8; i++) { float bx = fmodf(hsh((float)i, 5.0f) * 200.0f + t * 1.2f, 200.0f) - 100.0f; B(pos.x + bx, 78, pos.z + (hsh((float)i, 6.0f) - 0.5f) * 200, 24, 3, 12, 250, 250, 255, M_PLAIN); }
    rlDrawRenderBatchActive(); rlDisableBackfaceCulling();
    for (int cx = 0; cx < 8; cx++) for (int cz = 0; cz < 8; cz++) {
        if (!chunkLoaded[cx][cz]) continue;
        float dx = cx * 16 + 8 - pos.x, dz = cz * 16 + 8 - pos.z; if (dx * dx + dz * dz > 120.0f * 120.0f) continue;
        DrawMesh(chunkMesh[cx][cz], mcMat, MatrixIdentity());
    }
    rlEnableBackfaceCulling();
    for (auto& sp : specials) {
        if (fabsf(sp.x - pos.x) > 55 || fabsf(sp.z - pos.z) > 55) continue;
        int b = MCB[mcIdx(sp.x, sp.y, sp.z)]; float cx = sp.x + 0.5f, cz = sp.z + 0.5f, y = (float)sp.y;
        if (b == B_TORCH) { B(cx, y + 0.35f, cz, 0.12f, 0.7f, 0.12f, 120, 85, 45, M_WOOD); B(cx, y + 0.78f + 0.02f * sinf(t * 14 + sp.x), cz, 0.17f, 0.2f, 0.17f, 255, 190, 70, M_EMIT); }
        else if (b >= B_WHEAT0 && b <= B_WHEAT3) {
            int st2 = b - B_WHEAT0; float h = 0.25f + 0.22f * st2; int r = st2 == 3 ? 225 : 90 + st2 * 30, g = st2 == 3 ? 190 : 170 - st2 * 10, bl = st2 == 3 ? 60 : 50;
            for (int k = 0; k < 4; k++) B(cx + (k % 2 ? 0.25f : -0.25f), y + h / 2, cz + (k / 2 ? 0.25f : -0.25f), 0.12f, h, 0.12f, r, g, bl, M_PLAIN);
        }
        else if (b == B_FLOWER) { B(cx, y + 0.2f, cz, 0.05f, 0.4f, 0.05f, 60, 140, 50, M_PLAIN); float h2 = hsh((float)sp.x, (float)sp.z); B(cx, y + 0.45f, cz, 0.18f, 0.18f, 0.18f, h2 < 0.5f ? 240 : 250, h2 < 0.5f ? 70 : 220, h2 < 0.5f ? 90 : 60, M_PLAIN); }
        else if (b == B_BED) { B(cx, y + 0.28f, cz, 1.0f, 0.56f, 1.0f, 190, 40, 40, M_PLAIN); B(cx, y + 0.6f, cz - 0.25f, 0.7f, 0.12f, 0.3f, 235, 235, 235, M_PLAIN); }
    }
    for (auto& m : mobs) {
        if (fabsf(m.x - pos.x) > 70 || fabsf(m.z - pos.z) > 70) continue;
        if (m.type == 0) {
            Guest g; g.mutant = true; g.tell = 0.9f; g.skin = 3; g.hair = 4; g.shirt = 2; g.spot = (int)(m.x * 5);
            rlPushMatrix(); rlTranslatef(0, m.y, 0); drawPerson(m.x, m.z, m.x + sinf(m.face), m.z + cosf(m.face), g, t, 1.0f, true); rlPopMatrix();
        } else drawAnimal(m, t);
    }
    if (tgtHit && st == ST_PLAY && !gunUp && !camUp) {
        DrawCubeWires(Vector3{ tgtX + 0.5f, tgtY + 0.5f, tgtZ + 0.5f }, 1.01f, 1.01f, 1.01f, Col(0, 0, 0, 200));
    }
    rlPushMatrix(); rlTranslatef(0, (float)(SPAWN_Y + 1), 0); drawPortal(CX0 - 6.0f, CZ0 - 6.0f, 0, t, 70, 130, 255, 2.4f, 0.8f); rlPopMatrix();
}

static void drawStairs(float t)
{
    Color wl = Col(150, 160, 140, M_PAPER);
    DrawCube(Vector3{ 22.25f, -0.05f, -1.75f }, 4.5f, 0.1f, 8.5f, Col(100, 100, 105, M_PLAIN));
    DrawCube(Vector3{ 22.25f, 2.55f, -1.75f }, 4.7f, 0.1f, 8.7f, Col(120, 120, 112, M_CEIL));
    wallX(20.0f, -6, 2.5f, wl); wallX(24.5f, -6, 2.5f, wl); wallZ(-6, 20, 24.5f, wl);
    wallZ(2.5f, 20, 21, wl); wallZ(2.5f, 24, 24.5f, wl);
    DrawCube(Vector3{ 22.5f, 2.3f, 2.5f }, 3.0f, 0.4f, WT, wl);
    // stairs going down
    wallX(21.0f, 2.5f, 8, Col(110, 115, 105, M_PAPER)); wallX(24.0f, 2.5f, 8, Col(110, 115, 105, M_PAPER));
    for (int k = 0; k < 8; k++) DrawCube(Vector3{ 22.5f, -0.2f * (k + 1) - 0.05f, 3.0f + 0.5f * k }, 3.0f, 0.1f, 0.5f, Col(90, 90, 95, M_PLAIN));
    DrawCube(Vector3{ 22.5f, -0.8f, 7.3f }, 3.2f, 3.0f, 0.2f, Col(4, 4, 6, M_PLAIN));
    B(21.1f, 0.9f, 4.5f, 0.05f, 0.06f, 4.0f, 60, 55, 50, M_PLAIN);
    // lamp
    B(22.2f, 2.38f, -2.5f, 0.12f, 0.1f, 0.12f, 230, 255, 220, M_EMIT);
    // neighbours' doors
    B(20.07f, 1.0f, -3.0f, 0.06f, 2.0f, 1.0f, 70, 50, 35, M_WOOD);
    B(20.12f, 0.02f, -3.0f, 0.02f, 0.02f, 0.9f, 255, 200, 100, M_EMIT);
    B(24.43f, 1.0f, -1.0f, 0.06f, 2.0f, 1.0f, 60, 45, 32, M_WOOD);
    B(24.38f, 1.0f, -0.45f, 0.04f, 1.9f, 0.1f, 3, 3, 3, M_PLAIN);
    if (floorNo == 7) {
        float shk = doorShake > 0 ? nz() * 0.012f * doorShake * 4.0f : 0.0f;
        B(22.0f + shk, 1.05f, -5.93f, 1.0f, 2.1f, 0.08f, 75, 80, 85, M_PLAIN);
        B(22.0f, 1.05f, -5.98f, 1.1f, 2.15f, 0.04f, 50, 45, 40, M_WOOD);
        B(22.0f, 1.7f, -5.88f, 0.15f, 0.08f, 0.02f, 220, 210, 120, M_EMIT);
    } else {
        B(22.0f, 1.1f, -5.93f, 1.9f, 2.2f, 0.08f, 20, 20, 22, M_PLAIN);
        B(22.0f, 1.2f, -5.88f, 1.5f, 1.9f, 0.04f, 150, 180, 220, M_EMIT);
        B(21.5f, 0.15f, -5.4f, 0.8f, 0.3f, 0.8f, 225, 230, 240, 212);
        for (int i = 0; i < 8; i++) B(20.12f, 1.3f, -5.0f + i * 0.42f, 0.18f, 0.3f, 0.34f, 70 + (i % 3) * 20, 80, 90, M_PLAIN);
    }
}

static void drawStreet(float t)
{
    Color snow = Col(225, 230, 240, 212);
    bool city = (loc == L_CITY);
    Color groundC = snow;
    if (city) groundC = cityPhase ? Col(70, 65, 60, M_PLAIN) : Col(165, 165, 155, M_PLAIN);
    DrawCube(Vector3{ 65, -0.05f, 0 }, 90, 0.1f, 90, groundC);
    DrawCube(Vector3{ 65, 0.006f, 0 }, 50, 0.012f, 18, Col(60, 62, 68, 207));
    if (!city) for (int i = 0; i < 12; i++) DrawCube(Vector3{ 42 + hsh((float)i, 1) * 46, 0.03f, -8 + hsh((float)i, 2) * 16 }, 1.5f + hsh((float)i, 3) * 2.0f, 0.06f, 1.0f + hsh((float)i, 4) * 1.5f, snow);

    // our building (west)
    DrawCube(Vector3{ 34, 13, 0 }, 12, 26, 40, Col(88, 86, 82, M_PLAIN));
    facade(0, 40.0f, -20, 20, 26, 1, 1);
    B(40.05f, 1.2f, 0, 0.12f, 2.4f, 2.0f, 15, 14, 12, M_PLAIN);
    B(40.12f, 1.1f, 0, 0.05f, 2.0f, 1.6f, 120, 160, 200, M_EMIT);
    B(40.5f, 2.6f, 0, 0.9f, 0.15f, 2.6f, 60, 50, 45, M_PLAIN);
    // north side
    DrawCube(Vector3{ 54.5f, 7, -27 }, 29, 14, 14, Col(70, 72, 80, M_PLAIN)); facade(1, -20.0f, 40, 69, 14, 1, 2);
    DrawCube(Vector3{ 92.5f, 9, -27 }, 15, 18, 14, Col(64, 66, 74, M_PLAIN)); facade(1, -20.0f, 85, 100, 18, 1, 3);
    DrawCube(Vector3{ 77, 2.5f, -25 }, 16, 5, 10, Col(95, 85, 75, M_PLAIN));
    DrawCube(Vector3{ 77, 5.1f, -25 }, 16.4f, 0.2f, 10.4f, snow);
    // shop front
    B(77, 1.1f, -19.94f, 1.3f, 2.2f, 0.08f, 40, 30, 25, M_PLAIN);
    B(77, 1.15f, -19.9f, 0.95f, 1.85f, 0.05f, 255, 215, 130, M_EMIT);
    B(72, 1.5f, -19.93f, 2.4f, 1.3f, 0.06f, 255, 205, 110, M_EMIT);
    B(82, 1.5f, -19.93f, 2.4f, 1.3f, 0.06f, 255, 205, 110, M_EMIT);
    for (int k = 0; k < 6; k++) B(74.5f + k, 2.55f, -19.35f, 1.0f, 0.08f, 1.3f, (k % 2) ? 200 : 235, (k % 2) ? 40 : 235, (k % 2) ? 35 : 235, M_PLAIN);
    B(77, 3.6f, -19.88f, 4.6f, 0.9f, 0.1f, 40, 210, 95, M_EMIT);
    for (int k = 0; k < 5; k++) B(75.2f + k * 0.9f, 3.6f, -19.82f, 0.4f, 0.5f, 0.03f, 15, 60, 30, M_PLAIN);
    // south side
    DrawCube(Vector3{ 51, 10, 27 }, 22, 20, 14, Col(66, 68, 76, M_PLAIN)); facade(1, 20.0f, 40, 62, 20, -1, 4);
    DrawCube(Vector3{ 70, 4.5f, 27 }, 16, 9, 14, Col(78, 74, 70, M_PLAIN)); DrawCube(Vector3{ 66, 9.6f, 24 }, 5, 1.2f, 4, Col(60, 58, 55, M_PLAIN));
    DrawCube(Vector3{ 89, 8, 27 }, 22, 16, 14, Col(62, 64, 72, M_PLAIN)); facade(1, 20.0f, 78, 100, 16, -1, 5);
    // far ruins
    for (int i = 0; i < 12; i++) {
        float x = 100 + hsh((float)i, 9) * 30, z = -50 + i * 8.5f, h = 18 + hsh((float)i, 5) * 28;
        DrawCube(Vector3{ x, h / 2, z }, 9, h, 9, Col(38, 40, 48, M_PLAIN));
        if (i % 3 == 0) B(x - 4.6f, h - 3, z, 0.4f, 1.6f, 1.6f, 255, 120, 30, M_EMIT);
    }
    for (int i = 0; i < 8; i++) { float h = 20 + hsh((float)i, 7) * 20; DrawCube(Vector3{ 15.0f + hsh((float)i, 8) * 8, h / 2, -40 + i * 11.0f }, 8, h, 8, Col(38, 40, 48, M_PLAIN)); }
    // barricade
    B(91, 1.6f, 0, 2.0f, 3.2f, 40, 70, 50, 40, M_PLAIN);
    for (int k = 0; k < 7; k++) B(92.0f, 3.6f + hsh((float)k, 2) * 1.5f, -9 + k * 3.0f, 0.7f, 0.9f, 0.7f, 255, 130 + (int)(60 * hsh(k + t * 2.0f, 1)), 30, M_EMIT);
    // cars
    for (int i = 0; i < NCARS; i++) drawCar(CARS[i].x, CARS[i].z, CARS[i].yaw, CARS[i].col, false);
    // lamp posts
    for (int i = 0; i < 4; i++) {
        float x = LAMP[i][0], z = LAMP[i][1];
        B(x, 2.2f, z, 0.14f, 4.4f, 0.14f, 40, 40, 45, M_PLAIN); B(x + 0.5f, 4.35f, z, 1.0f, 0.1f, 0.1f, 40, 40, 45, M_PLAIN);
        bool on = (i == 1 || i == 2);
        B(x + 0.9f, 4.25f, z, 0.3f, 0.12f, 0.3f, on ? 255 : 70, on ? 235 : 70, on ? 170 : 70, on ? M_EMIT : M_PLAIN);
    }
    // burning barrels
    for (int i = 0; i < 3; i++) {
        float x = BARREL[i][0], z = BARREL[i][1];
        B(x, 0.45f, z, 0.7f, 0.9f, 0.7f, 100, 40, 30, M_PLAIN);
        if (!city || cityPhase) {
            B(x, 1.0f + 0.12f * sinf(t * 13.0f + i), z, 0.4f, 0.35f, 0.4f, 255, 150, 40, M_EMIT);
            B(x + 0.05f, 1.3f + 0.1f * sinf(t * 17.0f + i), z, 0.22f, 0.3f, 0.22f, 255, 230, 120, M_EMIT);
        }
    }
    // rubble
    for (int r = 0; r < 4; r++) {
        for (int k = 0; k < 7; k++) {
            float u = hsh((float)r, (float)k), v = hsh((float)r + 5, (float)k + 2), hh = RUBH[r] * (0.4f + 0.7f * hsh((float)k, (float)r));
            float x = RUBBLE[r].x1 + u * (RUBBLE[r].x2 - RUBBLE[r].x1), z = RUBBLE[r].z1 + v * (RUBBLE[r].z2 - RUBBLE[r].z1);
            int g = 70 + (int)(40 * hsh((float)k, 3));
            B(x, hh / 2, z, 1.0f + u, hh, 1.0f + v, g, g, g + 6, M_PLAIN);
            B(x, hh + 0.03f, z, 1.0f + u, 0.06f, 1.0f + v, 225, 230, 240, 212);
        }
        B((RUBBLE[r].x1 + RUBBLE[r].x2) / 2, 1.2f, (RUBBLE[r].z1 + RUBBLE[r].z2) / 2, 0.05f, 2.4f, 0.05f, 90, 50, 30, M_PLAIN);
    }
    // anomalies
    for (auto& a : anoms) if (a.room == 4) drawAnomStreet(a, t);
    drawNpcs(t); drawPicks(t);
    // snow / ash
    if (!city || cityPhase) for (auto& f : flakes) DrawCube(Vector3{ f.x, f.y, f.z }, 0.05f, 0.05f, 0.05f, city ? Col(170, 120, 100, M_EMIT) : Col(235, 240, 255, M_EMIT));
    if (city) { drawPortal(60, -4.5f, 1, t, 255, 90, 60, 2.6f, 0.9f); if (!cityPhase) drawSky(t, 255, 245, 200); }
}

static void drawShop(float t)
{
    Color pw = Col(200, 190, 160, M_PAPER);
    DrawCube(Vector3{ 123.5f, -0.05f, -0.75f }, 7, 0.1f, 7.5f, Col(215, 205, 175, M_FLOOR));
    DrawCube(Vector3{ 123.5f, 2.55f, -0.75f }, 7.2f, 0.1f, 7.7f, Col(190, 185, 165, M_CEIL));
    wallX(120.0f, -4.5f, 3, pw); wallX(127.0f, -4.5f, 3, pw); wallZ(-4.5f, 120, 127, pw);
    wallZ(3.0f, 120, 123, pw); wallZ(3.0f, 124.2f, 127, pw); DrawCube(Vector3{ 123.6f, 2.3f, 3.0f }, 1.2f, 0.4f, WT, pw);
    B(123.6f, 1.0f, 2.97f, 1.0f, 2.0f, 0.04f, 120, 150, 190, M_EMIT);       // glass door with snow glow
    // counter
    B(123.5f, 0.5f, -1.9f, 5.0f, 1.0f, 0.8f, 130, 95, 60, M_WOOD);
    B(123.5f, 1.02f, -1.9f, 5.1f, 0.05f, 0.9f, 200, 195, 185, M_PLAIN);
    B(125.2f, 1.2f, -1.95f, 0.5f, 0.3f, 0.4f, 50, 50, 55, M_PLAIN); B(125.2f, 1.32f, -1.74f, 0.3f, 0.15f, 0.02f, 90, 230, 120, M_EMIT);
    // goods
    const Color GC[4] = { Col(190, 50, 40), Col(60, 150, 70), Col(205, 170, 100), Col(70, 110, 190) };
    for (int row = 0; row < 4; row++) {
        float y = 0.5f + row * 0.5f;
        B(123.5f, y, -4.25f, 6.0f, 0.05f, 0.5f, 110, 80, 50, M_WOOD);
        for (int i = 0; i < 16; i++) if (hsh((float)i, (float)row) > 0.22f) { Color c = GC[(i + row) % 4]; B(120.6f + i * 0.4f, y + 0.14f, -4.25f, 0.15f, 0.22f, 0.15f, c.r, c.g, c.b, M_PLAIN); }
        B(120.3f, y, -1.0f, 0.5f, 0.05f, 5.0f, 110, 80, 50, M_WOOD);
        for (int i = 0; i < 12; i++) if (hsh((float)i + 3, (float)row) > 0.3f) { Color c = GC[(i + row + 1) % 4]; B(120.3f, y + 0.14f, -3.3f + i * 0.4f, 0.15f, 0.22f, 0.15f, c.r, c.g, c.b, M_PLAIN); }
    }
    for (int k = 0; k < 2; k++) {
        float x = k ? 125.0f : 122.0f;
        B(x, 0.6f, 0.8f, 0.8f, 1.2f, 1.6f, 110, 80, 50, M_WOOD);
        for (int i = 0; i < 6; i++) { Color c = GC[(i + k) % 4]; B(x - 0.2f + (i % 2) * 0.4f, 1.33f, 0.2f + (i / 2) * 0.5f, 0.2f, 0.26f, 0.2f, c.r, c.g, c.b, M_PLAIN); }
    }
    B(126.3f, 0.9f, 0.0f, 0.6f, 1.8f, 1.6f, 200, 210, 220, M_PLAIN); B(126.0f, 0.9f, 0.0f, 0.02f, 1.5f, 1.4f, 160, 200, 230, M_EMIT);
    B(123.5f, 2.3f, -4.4f, 2.0f, 0.25f, 0.03f, 255, 60, 120, M_EMIT);
    for (int k = 0; k < 6; k++) B(122.7f + k * 0.32f, 2.3f, -4.38f, 0.1f, 0.15f, 0.02f, 60, 10, 30, M_PLAIN);
    B(123.5f, 2.38f, -0.5f, 0.5f, 0.06f, 0.1f, 255, 255, 240, M_EMIT);
    drawPortal(126.9f, -3.4f, 1, t, 70, 130, 255, 2.2f, 0.7f);   // strange blue door
    // seller
    Guest sl; sl.skin = 2; sl.hair = 3; sl.shirt = 4;
    drawPerson(123.5f, -3.0f, 123.5f, 3.0f, sl, t);
}

struct RPs { int id; float x, y, z, yaw; };
static std::vector<RPs> rpSm;
static void drawRemotePlayers(float t)
{
    if (!online || net::status() != net::ONLINE) return;
    int mk = netKey(); if (mk < 0) return;
    float dt = GetFrameTime(), k = fminf(1.0f, dt * 12.0f);
    for (auto& p : net::players()) {
        if (p.key != mk) continue;
        RPs* r = nullptr; for (auto& q : rpSm) if (q.id == p.id) r = &q;
        if (!r) { rpSm.push_back(RPs{ p.id, p.x, p.y, p.z, p.yaw }); r = &rpSm.back(); }
        float dist = hypotf(p.x - r->x, p.z - r->z);
        r->x += (p.x - r->x) * k; r->y += (p.y - r->y) * k; r->z += (p.z - r->z) * k;
        float dy = p.yaw - r->yaw; while (dy > PI) dy -= 2 * PI; while (dy < -PI) dy += 2 * PI; r->yaw += dy * k;
        float feet = r->y - 1.62f;
        Color sh = SHIRT[p.id % 5], hr = HAIR[(p.id * 3) % 5], sk = SKIN[(p.id * 7) % 5];
        float sw = dist > 0.04f ? sinf(t * 9.0f + p.id) * 0.25f : 0.0f;
        rlPushMatrix();
        rlTranslatef(r->x, feet, r->z);
        rlRotatef((PI - r->yaw) * RAD2DEG, 0, 1, 0);
        DrawCube(Vector3{ -0.1f, 0.4f, sw * 0.4f }, 0.16f, 0.8f, 0.2f, Col(40, 45, 70, M_PLAIN));
        DrawCube(Vector3{ 0.1f, 0.4f, -sw * 0.4f }, 0.16f, 0.8f, 0.2f, Col(40, 45, 70, M_PLAIN));
        DrawCube(Vector3{ 0, 1.15f, 0 }, 0.5f, 0.7f, 0.26f, Col(sh.r, sh.g, sh.b, M_PLAIN));
        DrawCube(Vector3{ -0.33f, 1.1f, -sw * 0.3f }, 0.12f, 0.65f, 0.14f, Col(sh.r, sh.g, sh.b, M_PLAIN));
        DrawCube(Vector3{ 0.33f, 1.1f, sw * 0.3f }, 0.12f, 0.65f, 0.14f, Col(sh.r, sh.g, sh.b, M_PLAIN));
        DrawCube(Vector3{ 0, 1.68f, 0 }, 0.3f, 0.3f, 0.3f, Col(sk.r, sk.g, sk.b, M_PLAIN));
        DrawCube(Vector3{ 0, 1.86f, -0.02f }, 0.32f, 0.1f, 0.32f, Col(hr.r, hr.g, hr.b, M_PLAIN));
        if (p.flags & 1) DrawCube(Vector3{ 0, 1.4f, 0.28f }, 0.2f, 0.14f, 0.12f, Col(25, 25, 28, M_PLAIN));      // у друга камера в руках
        if (p.flags & 2) DrawCube(Vector3{ 0.22f, 1.25f, 0.35f }, 0.08f, 0.1f, 0.55f, Col(30, 30, 34, M_PLAIN)); // у друга оружие
        rlPopMatrix();
    }
}

static void drawWorld(float t)
{
    switch (loc) {
    case L_FLAT: drawFlat(t); break;
    case L_STAIRS: drawStairs(t); break;
    case L_STREET: drawStreet(t); break;
    case L_SHOP: drawShop(t); break;
    case L_FARM: drawFarm(t); break;
    case L_HOUSE: drawHouse(t); break;
    case L_BASE: drawBase(t); break;
    case L_FOREST: drawForest(t); break;
    case L_MAZE: drawMaze(t); break;
    case L_CASTLE: drawCastle(t); break;
    case L_CITY: drawStreet(t); break;
    case L_REALM: drawRealm(t); break;
    case L_MC: drawMC(t); break;
    }
    drawRemotePlayers(t);
}

// ----------------------------------------------------------------------------
//  2D low-res overlays (drawn inside the render texture)
// ----------------------------------------------------------------------------
static Color gray(Color c) { int v = (int)((c.r * 0.3f + c.g * 0.59f + c.b * 0.11f) * 0.9f); return Col(v, v, v); }

static void drawPeep(const Guest* g, bool cam, float t, float smile)
{
    auto C = [&](Color c) { return cam ? gray(c) : c; };
    DrawRectangleGradientV(0, 0, RW, RH, C(Col(36, 42, 34)), C(Col(8, 10, 8)));
    float fl = 0.75f + 0.25f * sinf(t * 31.0f) * sinf(t * 7.0f);
    DrawCircleGradient(RW / 2, 30, 170 * fl, C(Col(120, 115, 70)), Col(0, 0, 0, 0));
    DrawRectangle(0, (int)(RH * 0.78f), RW, RH, C(Col(14, 14, 12)));
    for (int i = 0; i < 6; i++) DrawRectangle(20 + i * 75, 0, 3, (int)(RH * 0.78f), C(Col(22, 26, 22)));   // wall seams

    if (g) {
        float cx = RW / 2.0f, cy = RH * 0.46f;
        float jx = 0, jy = 0;
        if (g->mutant) { int ph = (int)(t * 3.0f); if (ph % 4 == 0) { jx = (float)(((ph * 7919) % 5) - 2) * 0.8f; jy = (float)(((ph * 104729) % 3) - 1); } }
        cx += jx; cy += jy;
        Color sk = SKIN[g->skin];
        if (g->mutant) { float k = g->tell * 0.75f; sk = Col((int)(sk.r + (140 - sk.r) * k), (int)(sk.g + (150 - sk.g) * k), (int)(sk.b + (140 - sk.b) * k)); }
        Color sd = Col(sk.r * 3 / 4, sk.g * 3 / 4, sk.b * 3 / 4);
        Color hr = HAIR[g->hair], sh = SHIRT[g->shirt];
        DrawEllipse((int)cx, (int)(cy + 100), 90, 60, C(sh));
        DrawRectangle((int)cx - 13, (int)cy + 30, 26, 34, C(sd));
        DrawEllipse((int)cx, (int)cy - 6, 40, 50, C(hr));
        DrawEllipse((int)cx, (int)cy, 36, 46, C(sk));
        DrawEllipse((int)cx, (int)cy - 32, 34, 14, C(hr));
        DrawRectangle((int)cx - 3, (int)cy + 4, 6, 12, C(sd));

        float bs = 1.0f;
        bool canBlink = !g->mutant || g->tell < 0.45f;
        if (canBlink && fmodf(t + g->skin * 0.7f, 3.4f) < 0.13f) bs = 0.15f;
        for (int e = -1; e <= 1; e += 2) {
            int ex = (int)(cx + e * 15), ey = (int)(cy - 6);
            if (g->mutant) {
                DrawEllipse(ex, ey, 10, (int)(6 * bs) + 1, C(Col(240, 245, 240)));
                if (g->tell < 0.55f) DrawCircle(ex, ey, 1.5f, C(Col(120, 120, 120)));
            } else {
                DrawEllipse(ex, ey, 9, (int)(5 * bs) + 1, C(Col(225, 225, 220)));
                if (bs > 0.5f) DrawCircle(ex + (int)(sinf(t * 0.8f) * 2), ey, 3, C(Col(30, 25, 20)));
            }
            DrawRectangle(ex - 9, ey - 11, 18, 2, C(hr));
        }
        float sm = g->mutant ? 0.6f + 0.4f * g->tell : 0.0f;
        if (smile > 0) sm = g->mutant ? 1.35f : 0.35f;
        float mw = 12 + sm * 28; int my = (int)cy + 26;
        for (int i = 0; i < 12; i++) {
            float x0 = cx - mw / 2 + mw * i / 12, x1 = cx - mw / 2 + mw * (i + 1) / 12;
            float y0 = my + sinf(3.14159f * i / 12) * sm * 6, y1 = my + sinf(3.14159f * (i + 1) / 12) * sm * 6;
            DrawLineEx(Vector2{ x0, y0 }, Vector2{ x1, y1 }, 1.6f, C(Col(100, 30, 30)));
        }
        if (g->mutant && sm > 0.9f) DrawRectangle((int)(cx - mw / 2 + 3), my + (int)(sm * 3), (int)mw - 6, 3, C(Col(225, 220, 210)));
    } else {
        DrawText("...", RW / 2 - 8, RH / 2, 20, C(Col(60, 60, 60)));
    }
    if (cam) {
        for (int y = 0; y < RH; y += 2) DrawRectangle(0, y, RW, 1, Col(0, 0, 0, 70));
        DrawText("CAM 01  HALLWAY", 8, 8, 8, Col(200, 200, 200));
        DrawText(TextFormat("%02d:%02d", (int)gameMin / 60 % 24, (int)gameMin % 60), 8, 20, 8, Col(200, 200, 200));
        if (fmodf(t, 1.0f) < 0.6f) { DrawCircle(RW - 40, 12, 3, Col(220, 30, 30)); DrawText("REC", RW - 32, 8, 8, Col(220, 220, 220)); }
    } else {
        DrawRing(Vector2{ RW / 2.0f, RH / 2.0f }, 98, 420, 0, 360, 64, Col(0, 0, 0));
        DrawRing(Vector2{ RW / 2.0f, RH / 2.0f }, 94, 100, 0, 360, 64, Col(25, 20, 15));
    }
}

static void drawViewfinder(float t)
{
    Color w = Col(230, 230, 230, 220);
    int m = 24, L = 22;
    DrawRectangle(m, m, L, 1, w); DrawRectangle(m, m, 1, L, w);
    DrawRectangle(RW - m - L, m, L, 1, w); DrawRectangle(RW - m, m, 1, L, w);
    DrawRectangle(m, RH - m, L, 1, w); DrawRectangle(m, RH - m - L, 1, L, w);
    DrawRectangle(RW - m - L, RH - m, L, 1, w); DrawRectangle(RW - m, RH - m - L, 1, L, w);
    DrawRectangle(RW / 2 - 6, RH / 2, 13, 1, w); DrawRectangle(RW / 2, RH / 2 - 6, 1, 13, w);
    if (fmodf(t, 1.2f) < 0.7f) { DrawCircle(m + 6, m + 34, 2, Col(220, 30, 30)); }
    DrawText("REC", m + 12, m + 30, 8, w);
    DrawText(shotCd > 0 ? "..." : "READY", RW - m - 38, RH - m - 12, 8, w);
}

static void drawGun(float t)
{
    const Weapon& w = WEAPONS[curW];
    float bx = sinf(bob * 0.5f) * 2.0f, by = fabsf(cosf(bob * 0.5f)) * 1.5f;
    float lower = reloadT > 0 ? sinf(Clamp(reloadT / w.reload, 0, 1) * 3.14159f) * 45.0f : 0.0f;
    float ox = bx, oy = by + recoil * (curW == 6 ? 18.0f : 12.0f) + lower;
    Color metal = Col(30, 32, 36), hi = Col(78, 80, 90), wood = Col(100, 62, 36), wood2 = Col(70, 42, 24);
    float gx = RW * 0.82f + ox, gy = RH + 12 + oy, tx = RW * 0.60f + ox, ty = RH * 0.58f + oy, th = 7;
    switch (curW) {
    case 0: tx = RW * 0.66f + ox; ty = RH * 0.66f + oy; th = 8;
        DrawLineEx(Vector2{ gx, gy }, Vector2{ tx, ty }, th, metal); DrawLineEx(Vector2{ gx - 3, gy }, Vector2{ tx - 3, ty }, 1.5f, hi);
        DrawLineEx(Vector2{ gx + 6, RH + oy }, Vector2{ gx + 12, RH + 14 + oy }, 12, wood); break;
    case 2: tx = RW * 0.62f + ox; ty = RH * 0.62f + oy; th = 6;
        DrawLineEx(Vector2{ gx, gy }, Vector2{ tx, ty }, th, metal); DrawCircle((int)(gx - (gx - tx) * 0.25f), (int)(gy - (gy - ty) * 0.25f), 9, hi);
        DrawLineEx(Vector2{ gx + 6, RH + oy }, Vector2{ gx + 14, RH + 14 + oy }, 12, wood); break;
    case 3: tx = RW * 0.64f + ox; ty = RH * 0.60f + oy; th = 6;
        DrawLineEx(Vector2{ gx, gy }, Vector2{ tx, ty }, th + 2, metal); DrawLineEx(Vector2{ RW * 0.78f + ox, RH * 0.9f + oy }, Vector2{ RW * 0.76f + ox, RH + 10 + oy }, 8, hi); break;
    case 4: tx = RW * 0.56f + ox; ty = RH * 0.55f + oy; th = 6;
        DrawLineEx(Vector2{ gx, gy }, Vector2{ tx, ty }, th + 1, metal); DrawLineEx(Vector2{ RW * 0.80f + ox, RH * 0.88f + oy }, Vector2{ RW * 0.77f + ox, RH + 10 + oy }, 9, hi);
        DrawLineEx(Vector2{ RW * 0.9f + ox, RH * 0.85f + oy }, Vector2{ RW + 6.0f + ox, RH * 0.78f + oy }, 12, wood2); break;
    case 5: tx = RW * 0.55f + ox; ty = RH * 0.54f + oy; th = 8;
        DrawLineEx(Vector2{ gx, gy }, Vector2{ tx, ty }, th + 2, metal); DrawRectangle((int)(RW * 0.70f + ox), (int)(RH * 0.86f + oy), 38, 26, wood2);
        DrawLineEx(Vector2{ RW * 0.78f + ox, RH * 0.7f + oy }, Vector2{ RW * 0.70f + ox, RH * 0.9f + oy }, 5, hi); break;
    case 6: tx = RW * 0.50f + ox; ty = RH * 0.50f + oy; th = 5;
        DrawLineEx(Vector2{ gx, gy }, Vector2{ tx, ty }, th + 1, metal); DrawLineEx(Vector2{ gx - 2, gy - 18 }, Vector2{ tx + 22, ty + 10 }, 8, Col(15, 15, 18));
        DrawLineEx(Vector2{ RW * 0.9f + ox, RH * 0.85f + oy }, Vector2{ RW + 6.0f + ox, RH * 0.78f + oy }, 13, wood); break;
    default:
        DrawLineEx(Vector2{ gx, gy }, Vector2{ tx, ty }, 7, metal);
        DrawLineEx(Vector2{ gx + 6, gy }, Vector2{ tx + 6, ty }, 7, metal);
        DrawLineEx(Vector2{ gx - 2, gy }, Vector2{ tx - 2, ty }, 1.5f, hi);
        DrawLineEx(Vector2{ RW * 0.78f + ox, RH * 0.99f + oy }, Vector2{ RW * 0.68f + ox, RH * 0.75f + oy }, 13, wood);
        DrawLineEx(Vector2{ RW * 0.79f + ox, RH * 0.99f + oy }, Vector2{ RW * 0.695f + ox, RH * 0.75f + oy }, 2, wood2);
        break;
    }
    DrawCircle((int)tx + 3, (int)ty, 2.5f, Col(10, 10, 10));
    if (muzzle > 0) {
        DrawCircle((int)tx + 3, (int)ty - 2, 10.0f + GetRandomValue(0, 6), Col(255, 200, 90));
        DrawCircle((int)tx + 3, (int)ty - 2, 5.0f, Col(255, 255, 220));
    }
}

static void drawScare(float k)
{
    float j = nz() * 6;
    DrawRectangle(0, 0, RW, RH, Col(0, 0, 0, (int)(230 * Clamp(k * 1.5f, 0, 1))));
    int cx = RW / 2 + (int)j, cy = RH / 2 + (int)(nz() * 4);
    DrawEllipse(cx, cy, 70, 90, Col(190, 190, 180));
    DrawEllipse(cx - 24, cy - 20, 14, 18, Col(0, 0, 0)); DrawEllipse(cx + 24, cy - 20, 14, 18, Col(0, 0, 0));
    DrawCircle(cx - 24, cy - 18, 2, Col(255, 0, 0)); DrawCircle(cx + 24, cy - 18, 2, Col(255, 0, 0));
    DrawEllipse(cx, cy + 40, 26, 36, Col(0, 0, 0));
    for (int i = -3; i <= 3; i++) DrawLine(cx + i * 7, cy + 14, cx + i * 7, cy + 24, Col(220, 220, 200));
}

// ----------------------------------------------------------------------------
//  UI (native resolution)
// ----------------------------------------------------------------------------
static void T(const std::string& s, float x, float y, float size, Color c, bool shadow = true)
{
    if (shadow) DrawTextEx(font, s.c_str(), Vector2{ x + 2, y + 2 }, size, 1, Col(0, 0, 0, 200));
    DrawTextEx(font, s.c_str(), Vector2{ x, y }, size, 1, c);
}
static float TW(const std::string& s, float x, float y, float maxW, float size, Color c, bool draw = true)
{
    std::string line; float yy = y; size_t i = 0;
    std::vector<std::string> words;
    while (i <= s.size()) { size_t j = s.find(' ', i); if (j == std::string::npos) j = s.size(); words.push_back(s.substr(i, j - i)); i = j + 1; }
    for (auto& w : words) {
        std::string test = line.empty() ? w : line + " " + w;
        if (MeasureTextEx(font, test.c_str(), size, 1).x > maxW && !line.empty()) { if (draw) T(line, x, yy, size, c); yy += size * 1.25f; line = w; }
        else line = test;
    }
    if (!line.empty()) { if (draw) T(line, x, yy, size, c); yy += size * 1.25f; }
    return yy - y;
}
static float TC(const std::string& s, float cx, float y, float size, Color c)
{
    Vector2 m = MeasureTextEx(font, s.c_str(), size, 1);
    T(s, cx - m.x / 2, y, size, c);
    return m.x;
}

static void mcDrawHUD(int sw, int sh, float fs);
static void drawHUD(int sw, int sh, float fs)
{
    if (st == ST_PLAY) {
        T(TextFormat("ДЕНЬ %d / %d     %02d:%02d", day, TOTAL_DAYS, (int)gameMin / 60 % 24, (int)gameMin % 60), 16, 12, fs * 1.1f, Col(220, 215, 190));
        T("Рассудок", 16, 12 + fs * 1.5f, fs * 0.8f, Col(180, 180, 170));
        for (int i = 0; i < MAX_SANITY; i++) {
            Color c = i < sanity ? Col(190, 60, 60) : Col(60, 40, 40);
            DrawRectangle((int)(16 + fs * 4.6f + i * fs * 0.9f), (int)(12 + fs * 1.6f), (int)(fs * 0.7f), (int)(fs * 0.7f), c);
        }
        T(TextFormat("Гостей в квартире: %d   (к ночи нужно минимум %d живых)", (int)inside.size(), needGuests(day)), 16, 12 + fs * 2.8f, fs * 0.75f, Col(180, 180, 170));
        { const char* ss = TextFormat("Снимков: %d   Репортажей: %d", (int)photos.size(), reports); T(ss, sw - 16 - MeasureTextEx(font, ss, fs * 0.85f, 1).x, 12, fs * 0.85f, Col(180, 180, 170)); }
        if (!waiting.empty()) T("Кто-то стучит в дверь…", sw / 2 - fs * 5, sh - fs * 5.2f, fs * 0.95f, Col(230, 120, 100));
        if (msgT > 0) {
            float w = sw * 0.7f; float h = TW(msg, 0, 0, w, fs, WHITE, false);
            DrawRectangle((int)(sw / 2 - w / 2 - 12), (int)(sh * 0.12f - 8), (int)w + 24, (int)h + 16, Col(0, 0, 0, 150));
            TW(msg, sw / 2 - w / 2, sh * 0.12f, w, fs, Col(235, 230, 210));
        }
        if (!camUp) { DrawRectangle(sw / 2 - 2, sh / 2 - 2, 4, 4, Col(220, 220, 220, 150)); }
        {
            const char* LN[13] = { "Квартира", "Лестничная клетка", "Улица", "Магазин", "Мир 2: Ферма", "Мир 2: Дом на холме", "Мир 3: Подвал", "Мир 3: Утренний лес", "Мир 4: Лабиринт", "Мир 4: Замок", "Мир 5: Город", "Бесконечный путь", "Мир кубов" };
            float by = sh - fs * 6.6f;
            T(loc == L_REALM ? TextFormat("Мир %d: %s", 6 + realmIdx, THEMES[realmIdx % 7].name) : (loc == L_STAIRS ? TextFormat("%s, %d этаж", LN[loc], floorNo) : LN[loc]), 16, by, fs * 0.85f, Col(170, 170, 160));
            DrawRectangle(16, (int)(by + fs * 1.25f), (int)(fs * 8), (int)(fs * 0.8f), Col(50, 20, 20, 200));
            DrawRectangle(16, (int)(by + fs * 1.25f), (int)(fs * 8 * Clamp(hp / 100.0f, 0, 1)), (int)(fs * 0.8f), Col(190, 50, 45, 230));
            T(TextFormat("Здоровье %d", hp), 16 + fs * 8.3f, by + fs * 1.15f, fs * 0.8f, Col(220, 200, 190));
            T(TextFormat("%s %d/%d   Запасы: %d   Деньги: %d руб.   Убито: %d", WEAPONS[curW].name, magW[curW], ammoRes[WEAPONS[curW].ammoType], rations, money, totalKills), 16, by + fs * 2.3f, fs * 0.8f, Col(210, 205, 180));
            DrawRectangle(16, (int)(by + fs * 2.05f), (int)(fs * 8 * stam / 100.0f), (int)(fs * 0.14f), stamLock ? Col(200, 90, 60, 220) : Col(90, 190, 230, 220));
            { float wx = sw - 16.0f; for (int k = 6; k >= 0; k--) if (hasW[k]) { std::string nm = std::to_string(k + 1) + " " + WEAPONS[k].name; float wd = MeasureTextEx(font, nm.c_str(), fs * 0.75f, 1).x; wx -= wd + 14; T(nm, wx, sh - fs * 3.2f, fs * 0.75f, k == curW ? Col(255, 235, 150) : Col(130, 130, 120)); } }
        }
        {
            std::string q;
            if (loc == L_FARM || loc == L_HOUSE) q = std::string("Квест фермера: овцы ") + std::to_string(sheepDone) + "/5, урожай " + std::to_string(vegDone) + "/4" + (hasKey ? "  — ключ от подвала получен!" : "");
            else if (loc == L_BASE) q = "Светящаяся дверь ведёт дальше.";
            else if (loc == L_FOREST) q = "Найдите оранжевый портал на востоке. Берегитесь великанов.";
            else if (loc == L_MAZE) q = "Выберитесь из лабиринта — замок на востоке.";
            else if (loc == L_CASTLE) q = "В конце зала — красная дверь.";
            else if (loc == L_CITY && cityPhase == 1) q = "Вернитесь к красной двери!";
            else if (loc == L_MC) q = "Мир кубов: I — инвентарь и крафт. Древний портал рядом со стартом открыт — можно идти дальше.";
            else if (loc == L_REALM) q = "Дойдите до двери в конце дороги. Орды зомби! Tab — квесты.";
            if (!q.empty()) T(q, sw - 16 - MeasureTextEx(font, q.c_str(), fs * 0.85f, 1).x, 12 + fs * 1.4f, fs * 0.85f, Col(150, 220, 160));
        }
        if (loc == L_MC) mcDrawHUD(sw, sh, fs);
        if (gunUp && !camUp) { Color cc = hitMark > 0 ? Col(255, 60, 50, 230) : Col(255, 255, 255, 170); DrawRectangle(sw / 2 - 1, sh / 2 - 8, 2, 16, cc); DrawRectangle(sw / 2 - 8, sh / 2 - 1, 16, 2, cc); }
    }
}

static void drawCentered(const std::string& title, const std::string& body, const std::string& hint, int sw, int sh, float fs, Color tc)
{
    DrawRectangle(0, 0, sw, sh, Col(0, 0, 0, 215));
    TC(title, sw / 2.0f, sh * 0.2f, fs * 2.4f, tc);
    float w = sw * 0.62f; TW(body, sw / 2 - w / 2, sh * 0.38f, w, fs * 1.1f, Col(215, 210, 195));
    TC(hint, sw / 2.0f, sh * 0.86f, fs * 0.95f, Col(150, 150, 140));
}

// ----------------------------------------------------------------------------
//  Main
// ----------------------------------------------------------------------------

struct UiL { float ss, gap, ix, iy, cx, cy, rx, ry, rw, rh; };
static UiL uiL(int sw, int sh, float fs) { UiL L; L.ss = fs * 2.0f; L.gap = 4; L.ix = sw * 0.05f; L.iy = sh * 0.45f; L.cx = sw * 0.05f; L.cy = sh * 0.14f; L.rx = sw * 0.50f; L.ry = sh * 0.14f; L.rw = sw * 0.45f; L.rh = fs * 1.35f; return L; }
static Rectangle uiInvRect(const UiL& L, int i) { int row = i < 9 ? 3 : (i - 9) / 9, col = i < 9 ? i : (i - 9) % 9; return Rectangle{ L.ix + col * (L.ss + L.gap), L.iy + row * (L.ss + L.gap) + (i < 9 ? 10.0f : 0.0f), L.ss, L.ss }; }
static Rectangle uiChestRect(const UiL& L, int j) { return Rectangle{ L.cx + (j % 9) * (L.ss + L.gap), L.cy + (j / 9) * (L.ss + L.gap), L.ss, L.ss }; }
static Stack* uiSlotAt(const UiL& L, float mx, float my)
{
    Vector2 m = { mx, my };
    for (int i = 0; i < 36; i++) if (CheckCollisionPointRec(m, uiInvRect(L, i))) return &inv[i];
    if (mcUiMode == 1 && mcChest >= 0 && mcChest < (int)chests.size()) for (int j = 0; j < 27; j++) if (CheckCollisionPointRec(m, uiChestRect(L, j))) return &chests[mcChest].s[j];
    return nullptr;
}
static void mcUiClose()
{
    if (cursorStack.id) { addItem(cursorStack.id, cursorStack.n); cursorStack = Stack{ 0, 0 }; }
    mcChest = -1; st = ST_PLAY; DisableCursor();
}
static void slotClick(Stack& sl, bool right)
{
    if (!right) {
        if (cursorStack.id == 0) { if (sl.id) { cursorStack = sl; sl = Stack{ 0, 0 }; } }
        else if (sl.id == 0) { sl = cursorStack; cursorStack = Stack{ 0, 0 }; }
        else if (sl.id == cursorStack.id) { int a = std::min(cursorStack.n, itemMax(sl.id) - sl.n); sl.n += a; cursorStack.n -= a; if (cursorStack.n <= 0) cursorStack = Stack{ 0, 0 }; }
        else { Stack t2 = sl; sl = cursorStack; cursorStack = t2; }
    } else {
        if (cursorStack.id == 0 && sl.id) { int take = (sl.n + 1) / 2; cursorStack = Stack{ sl.id, take }; sl.n -= take; if (sl.n <= 0) sl = Stack{ 0, 0 }; }
        else if (cursorStack.id) {
            if (sl.id == 0) { sl = Stack{ cursorStack.id, 1 }; cursorStack.n--; }
            else if (sl.id == cursorStack.id && sl.n < itemMax(sl.id)) { sl.n++; cursorStack.n--; }
            if (cursorStack.n <= 0) cursorStack = Stack{ 0, 0 };
        }
    }
}
static void mcUiUpdate(int sw, int sh, float fs)
{
    if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_I) || IsKeyPressed(KEY_E) || IsKeyPressed(KEY_C)) { mcUiClose(); return; }
    UiL L = uiL(sw, sh, fs); Vector2 m = GetMousePosition();
    int maxRows = 14; int total = (int)RECIPES.size();
    float wh = GetMouseWheelMove(); if (wh != 0 && m.x > L.rx) { recScroll -= (int)wh; recScroll = std::max(0, std::min(std::max(0, total - maxRows), recScroll)); }
    bool lc = IsMouseButtonPressed(MOUSE_BUTTON_LEFT), rc = IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
    if (!lc && !rc) return;
    Stack* sl = uiSlotAt(L, m.x, m.y);
    if (sl) { slotClick(*sl, rc); PlaySound(sBlip); return; }
    if (lc && m.x > L.rx && m.x < L.rx + L.rw && m.y > L.ry && m.y < L.ry + maxRows * L.rh) {
        int idx = recScroll + (int)((m.y - L.ry) / L.rh);
        if (idx >= 0 && idx < total) { bool nt = nearBlock(B_TABLE, 4), nf = nearBlock(B_FURNACE, 4); if (canCraft(RECIPES[idx], nt, nf)) doCraft(RECIPES[idx]); else { PlaySound(sEmpty); } }
    }
}
static std::string firstGlyph(const std::string& n) { if (n.empty()) return ""; unsigned char c = (unsigned char)n[0]; int len = (c & 0x80) == 0 ? 1 : ((c & 0xE0) == 0xC0 ? 2 : 3); return n.substr(0, len); }
static void drawStack(const Rectangle& r, const Stack& s, float fs)
{
    if (!s.id) return;
    Color c = itemColor(s.id);
    DrawRectangle((int)(r.x + r.width * 0.17f), (int)(r.y + r.height * 0.17f), (int)(r.width * 0.66f), (int)(r.height * 0.66f), c);
    DrawRectangleLines((int)(r.x + r.width * 0.17f), (int)(r.y + r.height * 0.17f), (int)(r.width * 0.66f), (int)(r.height * 0.66f), Col(0, 0, 0, 160));
    int lum = (c.r + c.g + c.b) / 3; T(firstGlyph(itemName(s.id)), r.x + r.width * 0.36f, r.y + r.height * 0.24f, fs * 0.8f, lum > 120 ? Col(20, 20, 20) : Col(245, 245, 245), false);
    if (s.n > 1) T(std::to_string(s.n), r.x + r.width * 0.50f, r.y + r.height * 0.58f, fs * 0.7f, WHITE);
}
static void mcUiDraw(int sw, int sh, float fs)
{
    UiL L = uiL(sw, sh, fs); Vector2 m = GetMousePosition();
    DrawRectangle(0, 0, sw, sh, Col(0, 0, 0, 190));
    TC(mcUiMode == 1 ? "СУНДУК" : "ИНВЕНТАРЬ И КРАФТ", sw * 0.27f, sh * 0.04f, fs * 1.4f, Col(225, 220, 195));
    if (mcUiMode == 1 && mcChest >= 0 && mcChest < (int)chests.size()) for (int j = 0; j < 27; j++) { Rectangle r = uiChestRect(L, j); DrawRectangleRec(r, Col(60, 50, 35, 220)); DrawRectangleLinesEx(r, 1, Col(20, 15, 10, 255)); drawStack(r, chests[mcChest].s[j], fs); }
    for (int i = 0; i < 36; i++) { Rectangle r = uiInvRect(L, i); DrawRectangleRec(r, i < 9 ? Col(50, 55, 70, 230) : Col(45, 45, 52, 220)); DrawRectangleLinesEx(r, 1, i == sel ? Col(255, 230, 120, 255) : Col(15, 15, 20, 255)); drawStack(r, inv[i], fs); }
    T("Панель быстрого доступа", L.ix, L.iy + 3 * (L.ss + L.gap) + 10 + L.ss + 4, fs * 0.65f, Col(140, 140, 130));
    bool nt = nearBlock(B_TABLE, 4), nf = nearBlock(B_FURNACE, 4);
    T(std::string("Верстак рядом: ") + (nt ? "да" : "нет") + "     Печь рядом: " + (nf ? "да" : "нет") + "     (колесо мыши — прокрутка рецептов)", L.rx, L.ry - fs * 1.4f, fs * 0.7f, Col(190, 200, 180));
    int maxRows = 14;
    for (int row = 0; row < maxRows; row++) {
        int idx = recScroll + row; if (idx >= (int)RECIPES.size()) break;
        const Recipe& r = RECIPES[idx]; bool ok = canCraft(r, nt, nf);
        float y = L.ry + row * L.rh;
        DrawRectangle((int)L.rx, (int)y, (int)L.rw, (int)(L.rh - 2), ok ? Col(40, 80, 45, 220) : Col(35, 35, 40, 200));
        std::string need; for (auto& in : r.in) need += itemName(in.first) + " x" + std::to_string(in.second) + "  ";
        std::string stn = r.st == 1 ? " [верстак]" : (r.st == 2 ? " [печь]" : "");
        T(r.name + stn, L.rx + 6, y + 1, fs * 0.72f, ok ? Col(170, 255, 170) : Col(170, 170, 165), false);
        T(need, L.rx + 6, y + L.rh * 0.5f, fs * 0.52f, Col(140, 140, 135), false);
    }
    Stack* hov = uiSlotAt(L, m.x, m.y);
    if (hov && hov->id) T(itemName(hov->id), m.x + 14, m.y + 14, fs * 0.85f, Col(255, 245, 190));
    if (cursorStack.id) { Rectangle r = { m.x - L.ss / 2, m.y - L.ss / 2, L.ss, L.ss }; drawStack(r, cursorStack, fs); }
    TC("ЛКМ — взять/положить, ПКМ — половина/по одному, клик по рецепту — создать. I / Esc — закрыть", sw / 2.0f, sh * 0.93f, fs * 0.8f, Col(140, 140, 130));
}
static void mcDrawHUD(int sw, int sh, float fs)
{
    float ss = fs * 1.9f, w = 9 * (ss + 4), x0 = (sw - w) / 2, y0 = sh - ss - fs * 3.6f;
    for (int i = 0; i < 9; i++) {
        Rectangle r = { x0 + i * (ss + 4), y0, ss, ss };
        DrawRectangleRec(r, Col(20, 22, 30, 190)); DrawRectangleLinesEx(r, i == sel ? 3.0f : 1.0f, i == sel ? Col(255, 230, 120) : Col(90, 90, 100));
        drawStack(r, inv[i], fs);
    }
    if (inv[sel].id) TC(itemName(inv[sel].id), sw / 2.0f, y0 - fs * 1.2f, fs * 0.85f, Col(240, 235, 200));
    float hw = fs * 8;
    DrawRectangle((int)(sw - 16 - hw), (int)(12 + fs * 2.6f), (int)hw, (int)(fs * 0.7f), Col(40, 30, 10, 200));
    DrawRectangle((int)(sw - 16 - hw), (int)(12 + fs * 2.6f), (int)(hw * mcFood / 100.0f), (int)(fs * 0.7f), Col(220, 150, 40, 230));
    T("Сытость", sw - 16 - hw, 12 + fs * 3.35f, fs * 0.65f, Col(200, 180, 140));
    int hh = (int)(mcT * 24 * 60 + 6 * 60) % (24 * 60);
    T(TextFormat("%s  %02d:%02d", mcDaylight() < 0.3f ? "Ночь" : "День", hh / 60, hh % 60), sw - 16 - fs * 6.5f, 12 + fs * 4.1f, fs * 0.8f, mcDaylight() < 0.3f ? Col(150, 170, 255) : Col(255, 235, 150));
    if (mineT > 0.02f && tgtHit) { float need = mineTime(mcGet(tgtX, tgtY, tgtZ), inv[sel].id); float k = Clamp(mineT / need, 0, 1); DrawRectangle((int)(sw / 2 - fs * 2), (int)(sh / 2 + fs * 1.4f), (int)(fs * 4 * k), (int)(fs * 0.4f), Col(240, 230, 120, 230)); }
    T("I — инвентарь/крафт   ЛКМ — ломать/бить   ПКМ — ставить/использовать   Space — прыжок   G — огнестрел", 16, sh - fs * 2.6f, fs * 0.6f, Col(125, 125, 115));
}

static void computePrompt()
{
    promptAct = 0; promptIdx = -1; promptTxt.clear();
    if (camUp) return;
    Vector2 p = { pos.x, pos.z };
    switch (loc) {
    case L_FLAT:
        if (Vector2Distance(p, Vector2{ 0, -5.0f }) < 1.8f) {
            if (!waiting.empty()) { promptAct = 1; promptTxt = "[E] Подойти к двери — кто-то ждёт"; }
            else { promptAct = 2; promptTxt = "[E] Выйти из квартиры на лестницу"; }
        } else if (Vector2Distance(p, Vector2{ -3.4f, 1.6f }) < 1.9f) { promptAct = 3; promptTxt = "[E] Лечь спать (закончить день)"; }
        else if (Vector2Distance(p, Vector2{ -2.4f, -0.4f }) < 1.7f) { promptAct = 4; promptTxt = "[E] Сесть за ноутбук (блог)"; }
        break;
    case L_STAIRS:
        if (Vector2Distance(p, Vector2{ 22, -6 }) < 2.0f) { promptAct = floorNo == 7 ? 5 : 8; promptTxt = floorNo == 7 ? "[E] Войти в квартиру" : "[E] Выйти на улицу"; }
        else if (pos.z > 1.0f) { promptAct = floorNo == 7 ? 6 : 7; promptTxt = floorNo == 7 ? "[E] Спуститься вниз по лестнице" : "[E] Подняться на 7 этаж"; }
        break;
    case L_STREET:
        if (Vector2Distance(p, Vector2{ 40, 0 }) < 2.6f) { promptAct = 9; promptTxt = "[E] Зайти в подъезд"; }
        else if (Vector2Distance(p, Vector2{ 77, -20 }) < 2.8f) { promptAct = 10; promptTxt = "[E] Войти в магазин"; }
        else {
            for (size_t i = 0; i < npcs.size(); i++) if (!npcs[i].dead && !npcs[i].hostile && Vector2Distance(p, Vector2{ npcs[i].x, npcs[i].z }) < 2.4f) { promptAct = 13; promptIdx = (int)i; promptTxt = "[E] Заговорить"; break; }
        }
        break;
    case L_SHOP:
        if (Vector2Distance(p, Vector2{ 123.5f, 3.0f }) < 1.8f) { promptAct = 11; promptTxt = "[E] Выйти на улицу"; }
        else if (Vector2Distance(p, Vector2{ 126.7f, -3.4f }) < 1.7f) { promptAct = 14; promptTxt = "[E] Странная синяя дверь… войти"; }
        else if (Vector2Distance(p, Vector2{ 123.5f, -1.0f }) < 1.8f) { promptAct = 12; promptTxt = "[E] Поговорить с продавцом / купить"; }
        break;
    case L_FARM:
        if (Vector2Distance(p, Vector2{ 232, 36 }) < 2.4f) { promptAct = 15; promptTxt = "[E] Вернуться через дверь в магазин"; }
        else if (Vector2Distance(p, Vector2{ 246, 3.2f }) < 2.2f && pos.y > 3.5f) { promptAct = 16; promptTxt = "[E] Войти в дом"; }
        else {
            for (int i = 0; i < 6; i++) if (Vector2Distance(p, Vector2{ PLOTX[i], PLOTZ[i] }) < 1.9f && pos.y > 3.5f) {
                promptAct = 28; promptIdx = i;
                promptTxt = plots[i].state == 0 ? "[E] Посадить морковь" : (plots[i].state == 1 ? "[E] Грядка (растёт…)" : "[E] Собрать урожай"); break; }
            if (!promptAct) for (int i = 0; i < 5; i++) if (!sheep[i].penned && Vector2Distance(p, Vector2{ sheep[i].x, sheep[i].z }) < 2.4f) {
                promptAct = 29; promptIdx = i; promptTxt = sheep[i].follow ? "[E] Отпустить овцу" : "[E] Позвать овцу за собой (отведите её в загон)"; break; }
        }
        break;
    case L_HOUSE:
        if (Vector2Distance(p, Vector2{ 284, 2.8f }) < 1.8f) { promptAct = 17; promptTxt = "[E] Выйти из дома"; }
        else if (Vector2Distance(p, Vector2{ 284, -2.8f }) < 2.0f) { promptAct = 18; promptTxt = hasKey ? "[E] Спуститься в подвал" : "[E] Дверь в подвал (заперто)"; }
        break;
    case L_BASE:
        if (Vector2Distance(p, Vector2{ 303, 2.8f }) < 1.8f) { promptAct = 19; promptTxt = "[E] Подняться наверх"; }
        else if (Vector2Distance(p, Vector2{ 303, -2.8f }) < 2.0f) { promptAct = 20; promptTxt = "[E] Шагнуть в светящуюся дверь"; }
        break;
    case L_FOREST:
        if (Vector2Distance(p, Vector2{ 330, 0 }) < 2.4f) { promptAct = 21; promptTxt = "[E] Вернуться в мир кубов"; }
        else if (Vector2Distance(p, Vector2{ 428, 0 }) < 2.8f) { promptAct = 22; promptTxt = "[E] Войти в портал"; }
        break;
    case L_MAZE:
        if (Vector2Distance(p, Vector2{ 421, 0 }) < 2.4f) { promptAct = 23; promptTxt = "[E] Вернуться в лес"; }
        else if (Vector2Distance(p, Vector2{ 470, 0 }) < 2.6f) { promptAct = 24; promptTxt = "[E] Войти в замок"; }
        break;
    case L_CASTLE:
        if (Vector2Distance(p, Vector2{ 490, 9.8f }) < 1.8f) { promptAct = 25; promptTxt = "[E] Выйти к лабиринту"; }
        else if (Vector2Distance(p, Vector2{ 490, -9.8f }) < 2.0f) { promptAct = 26; promptTxt = "[E] Шагнуть в красную дверь"; }
        break;
    case L_MC:
        if (Vector2Distance(p, Vector2{ CX0 - 6.0f, CZ0 - 6.0f }) < 2.6f) { promptAct = 15; promptTxt = "[E] Вернуться через дверь в магазин"; }
        else if (Vector2Distance(p, Vector2{ CX0 + 8.5f, CZ0 + 8.0f }) < 3.6f) { promptAct = 40; promptTxt = "[E] Древний портал — войти"; }
        break;
    case L_REALM:
        if (Vector2Distance(p, Vector2{ RX0 + 1.5f, 0 }) < 2.6f) { promptAct = 31; promptTxt = realmIdx == 0 ? "[E] Вернуться в город" : "[E] Вернуться в предыдущий мир"; }
        else if (Vector2Distance(p, Vector2{ RX0 + 258.0f, 0 }) < 2.8f) { promptAct = 32; promptTxt = TextFormat("[E] Идти дальше — мир %d", 7 + realmIdx); }
        break;
    case L_CITY:
        if (Vector2Distance(p, Vector2{ 60, -4.5f }) < 2.4f) { if (cityPhase == 1) { promptAct = 30; promptTxt = "[E] Красная дверь ведёт дальше — в бесконечность"; } else { promptAct = 27; promptTxt = "[E] Вернуться через дверь в замок"; } }
        else for (size_t i = 0; i < npcs.size(); i++) if (!npcs[i].dead && Vector2Distance(p, Vector2{ npcs[i].x, npcs[i].z }) < 2.4f) { promptAct = 13; promptIdx = (int)i; promptTxt = "[E] Заговорить"; break; }
        break;
    }
}

// ----------------------------------------------------------------------------
//  Online: сессия, чат, имена над игроками
// ----------------------------------------------------------------------------
static std::string cfgLine(FILE* f) { char a[200] = { 0 }; if (!fgets(a, sizeof a, f)) return ""; std::string s = a; while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back(); return s; }
static void loadOnlineCfg()
{
    FILE* f = fopen("online.cfg", "r"); if (!f) return;
    std::string a = cfgLine(f), b = cfgLine(f), c = cfgLine(f), d = cfgLine(f);
    if (!a.empty()) oName = a; if (!b.empty()) oAddr = b; if (!c.empty()) oSrvName = c; (void)d;
    fclose(f);
}
static void saveOnlineCfg() { FILE* f = fopen("online.cfg", "w"); if (f) { fprintf(f, "%s\n%s\n%s\n\n", oName.c_str(), oAddr.c_str(), oSrvName.c_str()); fclose(f); } }
static void popUtf8(std::string& s) { while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back(); if (!s.empty()) s.pop_back(); }
static bool okChar(int cp) { return cp >= 32 && (cp < 127 || (cp >= 0x410 && cp <= 0x44F) || cp == 0x401 || cp == 0x451); }
static void startOnline()
{
    online = true; mcOnlineWorld = false; chatOpen = false; rpSm.clear();
    resetGame();                      // новая игра; мир кубов будет общим (seed и правки с сервера)
    st = ST_PLAY; DisableCursor();
    notify("Вы в сети. T — чат. Друзей видно в общих мирах: улица, магазин, порталы, мир кубов. Квартира у каждого своя.", 9);
}
static void leaveOnline()
{
    net::disconnect(); online = false; chatOpen = false; rpSm.clear();
    if (oHosting || oHostWait) { hostsrv::stop(); oHosting = oHostWait = false; }
    if (mcOnlineWorld) { mcOnlineWorld = false; mcReady = false; }
}
// Поля формы: режим 1 — [ник, адрес]; режим 2 — [название сервера, ник]
static int formFields(std::string** f, const char** lab, size_t* lim)
{
    if (oMode == 4) { f[0] = &oName; lab[0] = "Ваш ник"; lim[0] = 16; return 1; }
    if (oMode == 1) { f[0] = &oName; f[1] = &oAddr; lab[0] = "Ваш ник"; lab[1] = "Адрес сервера (например bore.pub:12345 или 203.0.113.7:7777)  —  Ctrl+V вставить"; lim[0] = 16; lim[1] = 60; return 2; }
    f[0] = &oSrvName; f[1] = &oName;
    lab[0] = "Название сервера"; lab[1] = "Ваш ник";
    lim[0] = 24; lim[1] = 16; return 2;
}
static void connectTo(const std::string& addr)
{
    std::string host = addr; int port = 7777; oHost = addr;
    while (!host.empty() && host.back() == ' ') host.pop_back();
    size_t c = host.rfind(':');
    if (c != std::string::npos) { int pv = atoi(host.c_str() + c + 1); if (pv > 0 && pv < 65536) port = pv; host = host.substr(0, c); }
    if (host.empty()) { oMsg = "Введите адрес сервера: внешний IP и порт, например 203.0.113.7:7777"; return; }
    if (oName.empty()) oName = "Игрок";
    oMsg.clear(); saveOnlineCfg(); net::connectTo(host, port, oName, "");
}
static void createServer()
{
    if (oName.empty()) oName = "Игрок";
    if (oSrvName.empty()) oSrvName = "Мой сервер";
    oMsg.clear(); saveOnlineCfg();
    hostsrv::start(7777, oSrvName.c_str()); oHostWait = true;
}
static void chatUpdate()
{
    for (int cp; (cp = GetCharPressed()) > 0;) { if (okChar(cp) && chatBuf.size() < 150) { int n = 0; const char* u = CodepointToUTF8(cp, &n); chatBuf.append(u, n); } }
    if (IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) popUtf8(chatBuf);
    if (IsKeyPressed(KEY_ENTER)) { if (!chatBuf.empty()) { net::sendChat(chatBuf); chatSent++; } chatBuf.clear(); chatOpen = false; }
    if (IsKeyPressed(KEY_ESCAPE)) { chatBuf.clear(); chatOpen = false; }
}
static void drawOnlineUI(int sw, int sh, float fs, Camera3D cam)
{
    if (!online || net::status() != net::ONLINE) return;
    if (st == ST_PLAY) {
        // имена над головами друзей
        int mk = netKey(); float scale = fminf((float)sw / RW, (float)sh / RH); float ox = (sw - RW * scale) / 2, oy = (sh - RH * scale) / 2;
        Vector3 fw = fwdVec();
        if (mk >= 0) for (auto& r : rpSm) {
            const net::Player* pl = nullptr; for (auto& q : net::players()) if (q.id == r.id) pl = &q;
            if (!pl || pl->key != mk) continue;
            Vector3 head = { r.x, r.y - 1.62f + 2.15f, r.z };
            Vector3 d = Vector3Subtract(head, pos); float dist = Vector3Length(d);
            if (dist < 0.5f || dist > 60.0f || Vector3DotProduct(d, fw) <= 0) continue;
            Vector2 sp = GetWorldToScreenEx(head, cam, RW, RH);
            float x = ox + sp.x * scale, y = oy + sp.y * scale;
            float w = MeasureTextEx(font, pl->name.c_str(), fs * 0.8f, 1).x;
            T(pl->name, x - w / 2, y - fs * 0.9f, fs * 0.8f, Col(255, 235, 150));
            { float bw = fs * 3.0f, hpf = Clamp(((pl->flags >> 8) & 31) / 20.0f, 0.0f, 1.0f);
              DrawRectangle((int)(x - bw / 2), (int)(y + fs * 0.05f), (int)bw, (int)(fs * 0.3f), Col(0, 0, 0, 170));
              DrawRectangle((int)(x - bw / 2 + 1), (int)(y + fs * 0.05f + 1), (int)((bw - 2) * hpf), (int)(fs * 0.3f - 2), hpf > 0.5f ? Col(90, 200, 90) : (hpf > 0.25f ? Col(230, 190, 60) : Col(220, 60, 50))); }
        }
        {   // верх по центру: статус; справа: панель сервера (не залезает на HUD слева)
            const char* on = TextFormat("ОНЛАЙН · игроков: %d    T — чат", (int)net::players().size() + 1);
            T(on, sw / 2.0f - MeasureTextEx(font, on, fs * 0.85f, 1).x / 2, 8, fs * 0.85f, Col(120, 220, 130));
        }
        if (oHosting) {
            const char* ad = hostsrv::address(); const char* inf = hostsrv::info(); const char* alt = hostsrv::alt();
            float pw = sw * 0.47f, px = sw - pw - 12, py = 8 + fs * 1.45f, pad = 8;
            std::string l1 = ad[0] ? std::string("Адрес: ") + ad + "   (F4 — копировать)" : (strstr(inf, "недоступ") ? std::string("Сервер «") + oSrvName + "» запущен, но из интернета не виден" : std::string("Сервер «") + oSrvName + "»: подбираю способ подключения...");
            float h = fs * 1.1f;
            if (inf[0]) h += TW(inf, 0, 0, pw - pad * 2, fs * 0.68f, WHITE, false);
            if (alt[0]) h += TW(alt, 0, 0, pw - pad * 2, fs * 0.62f, WHITE, false);
            DrawRectangle((int)px, (int)py, (int)pw, (int)(h + pad * 2), Col(0, 0, 0, 205));
            float yy = py + pad;
            T(l1, px + pad, yy, fs * 0.85f, ad[0] ? Col(255, 235, 150) : Col(200, 200, 190)); yy += fs * 1.1f;
            bool bad = !ad[0] && strstr(inf, "недоступ") != nullptr;
            if (inf[0]) yy += TW(inf, px + pad, yy, pw - pad * 2, fs * 0.68f, bad ? Col(240, 130, 110) : Col(200, 200, 190));
            if (alt[0]) TW(alt, px + pad, yy, pw - pad * 2, fs * 0.62f, Col(150, 200, 230));
            if (IsKeyPressed(KEY_F4) && ad[0]) { SetClipboardText(ad); notify("Адрес сервера скопирован", 3); }
            if (IsKeyPressed(KEY_F6)) { hostsrv::retryWithTunnel(); notify("Ищу туннель для подключения друзей...", 4); }
        }
    }
    // чат
    auto& ch = net::chat(); double tn = net::now();
    int shown = chatOpen ? 10 : 7; float y = sh * 0.62f - fs * 1.0f * shown;
    int start = std::max(0, (int)ch.size() - shown);
    for (int i = start; i < (int)ch.size(); i++) {
        double age = tn - ch[i].t; if (!chatOpen && age > 14.0) continue;
        int a = chatOpen ? 255 : (int)(255 * Clamp((float)(14.0 - age) / 3.0f, 0.0f, 1.0f));
        std::string line = ch[i].sys ? ch[i].text : ch[i].who + ": " + ch[i].text;
        T(line, 16, y, fs * 0.8f, ch[i].sys ? Col(200, 190, 120, a) : Col(225, 225, 215, a)); y += fs * 1.0f;
    }
    if (chatOpen) {
        DrawRectangle(12, (int)(sh * 0.62f), (int)(sw * 0.6f), (int)(fs * 1.5f), Col(0, 0, 0, 190));
        T(std::string("> ") + chatBuf + (fmodf((float)GetTime(), 1.0f) < 0.5f ? "_" : ""), 20, sh * 0.62f + fs * 0.25f, fs * 0.9f, WHITE);
        T("Enter — отправить   Esc — отмена   /who — список игроков", 16, sh * 0.62f + fs * 1.7f, fs * 0.65f, Col(140, 140, 130));
    }
}

int main()
{
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(1280, 720, "NightWatch PSX");
    ToggleBorderlessWindowed();   // start fullscreen (F11 toggles)
    buildWorlds();
    SetWindowMinSize(640, 360);
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    ChangeDirectory(GetApplicationDirectory());
    rngState ^= (unsigned)time(NULL); SetRandomSeed((unsigned)time(NULL));
    InitAudioDevice();
    loadSettings(); SetMasterVolume(masterVol); loadOnlineCfg();

    // font with Cyrillic
    {
        std::vector<int> cp;
        for (int c = 32; c < 127; c++) cp.push_back(c);
        for (int c = 0x410; c <= 0x44F; c++) cp.push_back(c);
        cp.push_back(0x401); cp.push_back(0x451);
        int extra[] = { 0x2026, 0x2014, 0x2013, 0xAB, 0xBB, 0x2116, 0x2265, 0xB7, 0x2190, 0x2191, 0x2192, 0x2193 };
        for (int c : extra) cp.push_back(c);
        font = FileExists("assets/font.ttf") ? LoadFontEx("assets/font.ttf", 40, cp.data(), (int)cp.size())
                                              : LoadFontFromMemory(".ttf", EMB_FONT, (int)EMB_FONT_LEN, 40, cp.data(), (int)cp.size());
        if (font.texture.id == 0) font = GetFontDefault();
        SetTextureFilter(font.texture, TEXTURE_FILTER_BILINEAR);
    }

    rlSetClipPlanes(0.08, 420.0);
    rt = LoadRenderTexture(RW, RH);
    SetTextureFilter(rt.texture, TEXTURE_FILTER_POINT);
    if (FileExists("assets/shaders/world.fs")) {
        worldSh = LoadShader("assets/shaders/world.vs", "assets/shaders/world.fs");
        postSh = LoadShader(NULL, "assets/shaders/post.fs");
    } else {   // exe запущен без папки assets: берём встроенные шейдеры
        worldSh = LoadShaderFromMemory(EMB_WORLD_VS, EMB_WORLD_FS);
        postSh = LoadShaderFromMemory(NULL, EMB_POST_FS);
    }
    mcMat = LoadMaterialDefault(); mcMat.shader = worldSh;
    lViewPos = GetShaderLocation(worldSh, "viewPos"); lLpos = GetShaderLocation(worldSh, "lpos"); lLcol = GetShaderLocation(worldSh, "lcol");
    lTime = GetShaderLocation(worldSh, "time"); lLightning = GetShaderLocation(worldSh, "lightning"); lRes = GetShaderLocation(worldSh, "res");
    lAmb = GetShaderLocation(worldSh, "ambient"); lFogK = GetShaderLocation(worldSh, "fogK"); lFogCol = GetShaderLocation(worldSh, "fogCol");
    pTime = GetShaderLocation(postSh, "time"); pGlitch = GetShaderLocation(postSh, "glitch"); pFlash = GetShaderLocation(postSh, "flash");
    pTint = GetShaderLocation(postSh, "tint"); pRes = GetShaderLocation(postSh, "res");
    Vector2 resV = { (float)RW, (float)RH };
    SetShaderValue(worldSh, lRes, &resV, SHADER_UNIFORM_VEC2);
    SetShaderValue(postSh, pRes, &resV, SHADER_UNIFORM_VEC2);

    buildSounds();
    SetMasterVolume(masterVol); SetSoundVolume(sKnock, 1.0f); SetSoundVolume(sThump, 1.0f);
    SetSoundVolume(sStep, 0.3f); SetSoundVolume(sThunder, 0.8f); SetSoundVolume(sScare, 1.0f); SetSoundVolume(sWhisper, 0.3f); SetSoundVolume(sShot, 1.0f); SetSoundVolume(sAlarm, 0.5f); SetSoundVolume(sCreak, 0.6f);

    const char* INTRO[] = {
        "Неделю назад ты купил квартиру в старой панельной многоэтажке. Три комнаты, коридор, окна во двор. Почти даром.",
        "Соседи шепчутся: раньше здесь жила одинокая бабушка. Она умерла здесь, одна, при загадочных обстоятельствах. Из-за дурной славы квартиру продали за бесценок.",
        "Ты — фотограф городской газеты. По вечерам ведёшь блог о мистике и городских легендах. Тебе казалось, что это просто байки.",
        "Но сегодня над городом вспыхнуло небо. Ядерный взрыв. Радиоактивный дождь. Люди меняются. По ночам на улицы выходят те, кто уже не люди.",
        "Не выходи наружу. Открывай дверь только тем, кто ещё человек. Выживи 10 дней." };

    Camera3D cam = { 0 };
    cam.up = Vector3{ 0, 1, 0 }; cam.fovy = 65; cam.projection = CAMERA_PERSPECTIVE;

    while (!WindowShouldClose()) {
        float dt = fminf(GetFrameTime(), 0.05f);
        float t = (float)GetTime();
        int sw = GetScreenWidth(), sh = GetScreenHeight();
        float fs = sh / 30.0f;
        if (IsKeyPressed(KEY_F11)) ToggleBorderlessWindowed();

        // ---------- network ----------
        if (st == ST_MENU && (online || mcOnlineWorld)) leaveOnline();
        if (online || st == ST_ONLINE) net::update();
        if (online) {
            if (net::status() != net::ONLINE) {   // связь потеряна: продолжаем офлайн, общий мир больше не сохраняется
                online = false; chatOpen = false; rpSm.clear();
                notify(std::string("Связь с сервером потеряна (") + net::error() + "). Вы играете офлайн.", 9.0f);
            } else {
                if (mcReady && mcOnlineWorld) applyNetEdits();
                { int mk = netKey(); if (mk >= 0) for (auto& q : net::players()) if (q.key == mk) metFriend = true; }
                { float fdt = GetFrameTime(); invulnT = fmaxf(0, invulnT - fdt); lastHitT = fmaxf(0, lastHitT - fdt); }
                for (auto& h : net::hurts()) {   // нас ранили другие игроки
                    if (invulnT > 0 || st != ST_PLAY) continue;
                    hp -= h.dmg; hurtT = 0.45f; PlaySound(sHurt); lastHitBy = h.from; lastHitT = 12.0f;
                }
                net::hurts().clear();
                net::sendPos(netKey(), pos.x, pos.y, pos.z, yaw, pitch, (camUp ? 1 : 0) | (gunUp ? 2 : 0) | ((int)Clamp(hp / 5.0f, 0.0f, 20.0f) << 8));
            }
        }

        // ---------- ambient audio (always) ----------
        static bool musStarted = false;
        if (!musStarted && st != ST_MENU) { PlayMusicStream(mRain); PlayMusicStream(mDrone); PlayMusicStream(mWind); musStarted = true; }
        if (musStarted) {
            UpdateMusicStream(mRain); UpdateMusicStream(mDrone); UpdateMusicStream(mWind);
            SetMusicVolume(mRain, (rainOn && loc == L_FLAT) ? 0.10f : 0.0f);
            bool rw = (loc == L_FLAT || loc == L_STAIRS || loc == L_STREET || loc == L_SHOP);
            SetMusicVolume(mDrone, rw ? 0.26f : (loc == L_CASTLE || loc == L_BASE || loc == L_REALM ? 0.22f : 0.06f));
            SetMusicVolume(mWind, loc == L_STREET ? 0.5f : (loc == L_STAIRS ? 0.12f : (loc == L_FARM || loc == L_FOREST || loc == L_MAZE || loc == L_REALM ? 0.22f : (loc == L_CITY ? (cityPhase ? 0.5f : 0.15f) : 0.04f))));
        }
        if (blackT > 0) blackT -= dt * 0.8f;
        hurtT = fmaxf(0, hurtT - dt); muzzle = fmaxf(0, muzzle - dt); recoil = fmaxf(0, recoil - dt * 4.0f);
        if (stepSeq > 0) { stepT -= dt; if (stepT <= 0) { PlaySound(sStep); stepT = 0.28f; stepSeq--; } }
        if (msgT > 0) msgT -= dt;

        float glitch = 0, flashPost = 0; Vector3 tint = { 1, 1, 1 };

        // =================== UPDATE ===================
        if (chatOpen && st == ST_PLAY) {
            chatUpdate();
        } else if (st == ST_MENU) {
            if (IsKeyPressed(KEY_S)) { settingsFrom = ST_MENU; st = ST_SETTINGS; setRow = 0; }
            if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_DOWN)) { menuSel = 1 - menuSel; PlaySound(sBlip); }
            if (IsKeyPressed(KEY_ONE)) menuSel = 0;
            if (IsKeyPressed(KEY_TWO)) menuSel = 1;
            if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_ONE) || IsKeyPressed(KEY_TWO)) {
                PlaySound(sBlip);
                if (menuSel == 0) { st = ST_INTRO; introIdx = 0; }               // офлайн: как раньше
                else { st = ST_ONLINE; oMode = 0; menuSel = 0; oMsg.clear(); while (GetCharPressed() > 0) {} }   // онлайн
            }
            if (IsKeyPressed(KEY_ESCAPE)) break;
        } else if (st == ST_ONLINE) {
            bool busy = net::status() == net::CONNECTING || oHostWait;
            if (oHostWait) {   // ждём запуск встроенного сервера, затем входим в него
                if (hostsrv::error()[0]) { oMsg = hostsrv::error(); hostsrv::stop(); oHostWait = false; }
                else if (hostsrv::listening() && net::status() == net::OFF) { oHosting = true; oHost = "127.0.0.1:7777"; net::connectTo("127.0.0.1", 7777, oName, ""); }
            }
            if (oMode == 0) {
                if (IsKeyPressed(KEY_UP)) { menuSel = (menuSel + 2) % 3; PlaySound(sBlip); }
                if (IsKeyPressed(KEY_DOWN)) { menuSel = (menuSel + 1) % 3; PlaySound(sBlip); }
                if (IsKeyPressed(KEY_ONE)) menuSel = 0;
                if (IsKeyPressed(KEY_TWO)) menuSel = 1;
                if (IsKeyPressed(KEY_THREE)) menuSel = 2;
                if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_ONE) || IsKeyPressed(KEY_TWO) || IsKeyPressed(KEY_THREE)) {
                    oMode = menuSel == 0 ? 3 : (menuSel == 1 ? 1 : 2); oField = 0; oMsg.clear(); while (GetCharPressed() > 0) {}
                    if (oMode == 3) { listSel = 0; slist::refresh(); }
                }
                if (IsKeyPressed(KEY_ESCAPE)) { st = ST_MENU; menuSel = 1; }
            } else if (oMode == 3) {   // список серверов: выбрал и нажал ENTER
                const std::vector<slist::Entry>& L = slist::list(); int n = slist::state() == 2 ? (int)L.size() : 0;
                if (listSel >= n) listSel = n ? n - 1 : 0;
                { static double listT = 0; double nowT = GetTime();
                  if (IsKeyPressed(KEY_R) || slist::state() == 1) listT = nowT;
                  else if (!busy && slist::state() != 0 && nowT - listT > 10.0) { listT = nowT; slist::refresh(); } }   // список обновляется сам
                if (!busy) {
                    if (n && IsKeyPressed(KEY_UP)) { listSel = (listSel + n - 1) % n; PlaySound(sBlip); }
                    if (n && IsKeyPressed(KEY_DOWN)) { listSel = (listSel + 1) % n; PlaySound(sBlip); }
                    if (IsKeyPressed(KEY_R)) { oMsg.clear(); slist::refresh(); }
                    if (IsKeyPressed(KEY_N)) { oMode = 4; oField = 0; while (GetCharPressed() > 0) {} }
                    if (n && IsKeyPressed(KEY_ENTER)) connectTo(L[listSel].addr);
                }
                if (IsKeyPressed(KEY_ESCAPE)) { net::disconnect(); oMode = 0; oMsg.clear(); }
            } else {
                std::string* F[3]; const char* LB[3]; size_t LM[3]; int nf = formFields(F, LB, LM);
                if (oField >= nf) oField = 0;
                std::string& fld = *F[oField]; size_t lim = LM[oField];
                for (int cp; (cp = GetCharPressed()) > 0;) { if (!busy && cp >= 32 && cp < 127 && fld.size() < lim) fld += (char)cp; else if (!busy && okChar(cp) && oField != (oMode == 1 ? 1 : -1) && fld.size() < lim) { int n = 0; const char* u = CodepointToUTF8(cp, &n); fld.append(u, n); } }
                if (!busy && (IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL)) && IsKeyPressed(KEY_V)) {
                    const char* cb = GetClipboardText();
                    if (cb) for (const char* c = cb; *c && fld.size() < lim; c++) if (*c >= 33 && *c < 127) fld += *c;
                }
                if (!busy && (IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE))) popUtf8(fld);
                if (!busy && IsKeyPressed(KEY_TAB)) oField = (oField + 1) % nf;
                if (!busy && IsKeyPressed(KEY_DOWN)) oField = (oField + 1) % nf;
                if (!busy && IsKeyPressed(KEY_UP)) oField = (oField + nf - 1) % nf;
                if (!busy && IsKeyPressed(KEY_ENTER)) { if (oMode == 1) connectTo(oAddr); else if (oMode == 4) { saveOnlineCfg(); oMode = 3; } else createServer(); }
                if (IsKeyPressed(KEY_ESCAPE)) { net::disconnect(); if (oHostWait) { hostsrv::stop(); oHostWait = false; } oMode = (oMode == 4) ? 3 : 0; oMsg.clear(); }
            }
            if (net::status() == net::ONLINE) { oMode = 0; oHostWait = false; startOnline(); }
            else if (net::status() == net::FAILED) { oMsg = net::error(); net::disconnect(); if (oHostWait || oHosting) { hostsrv::stop(); oHostWait = oHosting = false; } }
        } else if (st == ST_INTRO) {
            if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE)) {
                PlaySound(sBlip); introIdx++;
                if (introIdx >= 5) { resetGame(); st = ST_PLAY; DisableCursor(); }
            }
            if (IsKeyPressed(KEY_ESCAPE)) { resetGame(); st = ST_PLAY; DisableCursor(); }
        } else if (st == ST_MCUI) {
            mcUiUpdate(sw, sh, fs);
        } else if (st == ST_SETTINGS) {
            if (IsKeyPressed(KEY_DOWN)) setRow = (setRow + 1) % 5;
            if (IsKeyPressed(KEY_UP)) setRow = (setRow + 4) % 5;
            int dl = (IsKeyPressed(KEY_RIGHT) ? 1 : 0) - (IsKeyPressed(KEY_LEFT) ? 1 : 0);
            if (dl != 0 || IsKeyPressed(KEY_ENTER)) {
                switch (setRow) {
                case 0: mouseSens = Clamp(mouseSens + 0.1f * dl, 0.2f, 4.0f); break;
                case 1: masterVol = Clamp(masterVol + 0.1f * dl, 0.0f, 1.0f); SetMasterVolume(masterVol); break;
                case 2: fovBase = Clamp(fovBase + 5.0f * dl, 60.0f, 100.0f); break;
                case 3: rainOn = !rainOn; break;
                case 4: invertY = !invertY; break;
                }
                PlaySound(sBlip);
            }
            if (IsKeyPressed(KEY_ESCAPE)) { saveSettings(); st = settingsFrom; }
        } else if (st == ST_PAUSE) {
            if (IsKeyPressed(KEY_S)) { settingsFrom = ST_PAUSE; st = ST_SETTINGS; setRow = 0; }
            if (IsKeyPressed(KEY_ESCAPE)) { st = ST_PLAY; DisableCursor(); }
            if (IsKeyPressed(KEY_M)) rainOn = !rainOn;
            if (IsKeyPressed(KEY_Q)) { st = ST_MENU; loc = L_FLAT; EnableCursor(); }
        } else if (st == ST_PLAY) {
            if (online && IsKeyPressed(KEY_T)) { chatOpen = true; chatBuf.clear(); while (GetCharPressed() > 0) {} }
            bool realWorld = (loc == L_FLAT || loc == L_STAIRS || loc == L_STREET || loc == L_SHOP);
            if (realWorld) gameMin += dt * TIME_SPEED;
            if (gameMin >= FORCE_SLEEP) {
                if (loc != L_FLAT) { gameOver("НОЧЬ ЗАСТАЛА ВАС СНАРУЖИ", "Вы не успели вернуться в квартиру до темноты. На улице вас ждали те, кто выходит по ночам."); }
                else { notify("Вы засыпаете от усталости…"); startNight(); }
            }
            if (st == ST_PLAY && !nightWarned && gameMin >= 21 * 60 + 30 && loc != L_FLAT) { nightWarned = true; notify("Скоро полная темнота! Возвращайтесь в квартиру!", 6.0f); }
            if (hp <= 0 && st == ST_PLAY && online && lastHitBy >= 0 && lastHitT > 0) {   // убил другой игрок: возрождение
                std::string who = "игрок"; for (auto& q : net::players()) if (q.id == lastHitBy) who = q.name;
                net::sendKill(lastHitBy); lastHitBy = -1; lastHitT = 0;
                hp = 100; invulnT = 4.0f; mobs.clear(); mcVy = 0;
                if (loc == L_MC) { teleport(L_MC, CX0 + 0.5f, CZ0 - 2.5f, 3.14159f); pos.y = SPAWN_Y + 1 + 1.62f; }
                else teleport(L_FLAT, 0.0f, 1.5f, 0.0f);
                notify("Вас убил " + who + ". Вы возродились (4 секунды защиты).", 5.0f);
            }
            if (hp <= 0 && st == ST_PLAY) {
                if (loc == L_MC) { hp = 100; mcFood = 100; mcVy = 0; mobs.clear(); teleport(L_MC, CX0 + 0.5f, CZ0 - 2.5f, 3.14159f); pos.y = SPAWN_Y + 1 + 1.62f; notify("Вы погибли… и возродились у спавна. Вещи при вас.", 5.0f); }
                else gameOver("ВЫ ПОГИБЛИ", "Мутанты растерзали вас на улице.");
            }
            if (IsKeyPressed(KEY_ESCAPE)) { st = ST_PAUSE; EnableCursor(); }

            // look
            Vector2 md = GetMouseDelta();
            float sens = (camUp ? 0.0013f : 0.0024f) * mouseSens;
            yaw += md.x * sens; pitch -= md.y * sens * (invertY ? -1.0f : 1.0f); pitch = Clamp(pitch, -1.35f, 1.35f);
            // move: fast, snappy, stamina sprint + dash (Space)
            Vector3 fw = { sinf(yaw), 0, -cosf(yaw) }, rg = { cosf(yaw), 0, sinf(yaw) };
            float mx = (float)(IsKeyDown(KEY_W) - IsKeyDown(KEY_S)), mz = (float)(IsKeyDown(KEY_D) - IsKeyDown(KEY_A));
            Vector3 dir = Vector3Add(Vector3Scale(fw, mx), Vector3Scale(rg, mz));
            bool wantMove = Vector3Length(dir) > 0.01f;
            if (wantMove) dir = Vector3Normalize(dir);
            bool sprinting = false;
            float top = camUp ? 1.8f : 3.8f;
            if (!camUp && wantMove && IsKeyDown(KEY_LEFT_SHIFT) && stam > 1.0f && !stamLock) { sprinting = true; top = 6.2f; stam -= dt * 22.0f; if (stam <= 0) { stam = 0; stamLock = true; } }
            if (!sprinting) stam = fminf(100.0f, stam + dt * 18.0f);
            if (stam > 30.0f) stamLock = false;
            dashCd = fmaxf(0, dashCd - dt);
            if (!camUp && loc != L_MC && IsKeyPressed(KEY_SPACE) && dashCd <= 0 && stam >= 25.0f) { dashT = 0.18f; dashCd = 0.9f; stam -= 25.0f; dashDir = wantMove ? dir : fw; SetSoundPitch(sStep, 0.5f); PlaySound(sStep); }
            vel = Vector3Lerp(vel, wantMove ? Vector3Scale(dir, top) : Vector3{ 0, 0, 0 }, Clamp(dt * (wantMove ? 13.0f : 15.0f), 0.0f, 1.0f));
            Vector3 mv = vel;
            if (dashT > 0) { mv = Vector3Scale(dashDir, 15.0f); dashT -= dt; }
            float spd = Vector3Length(mv);
            bool moving = spd > 0.3f;
            if (loc == L_MC) {
                mcStepPlayer(mv, dt, IsKeyDown(KEY_SPACE));
                if (moving && mcGround) { bob += dt * spd * 2.4f; stepAcc += dt * spd; if (stepAcc > 2.6f) { stepAcc = 0; SetSoundPitch(sStep, 0.8f + frand() * 0.4f); PlaySound(sStep); } }
            }
            if (moving && loc != L_MC) {
                float nx = pos.x + mv.x * dt, nz2 = pos.z + mv.z * dt;
                if (walkable(nx, pos.z)) pos.x = nx; else vel.x = 0;
                if (walkable(pos.x, nz2)) pos.z = nz2; else vel.z = 0;
                bob += dt * spd * 2.4f; stepAcc += dt * spd;
                if (stepAcc > 2.6f) { stepAcc = 0; SetSoundPitch(sStep, 0.8f + frand() * 0.4f); PlaySound(sStep); }
            }
            if (loc != L_MC) { float ty = 1.6f + (moving ? sinf(bob) * 0.03f : 0.0f) + (loc == L_FARM ? hillH(pos.x, pos.z) : 0.0f); pos.y = (loc == L_FARM) ? Lerp(pos.y, ty, dt * 10.0f) : ty; }

            // camera device
            if (IsKeyPressed(KEY_F)) { camUp = !camUp; if (camUp) gunUp = false; PlaySound(sBlip); }
            if (IsKeyPressed(KEY_G)) { gunUp = !gunUp; if (gunUp) camUp = false; PlaySound(sPump); }
            fireCd = fmaxf(0, fireCd - dt); hitMark = fmaxf(0, hitMark - dt);
            for (int i = 0; i < 7; i++) if (IsKeyPressed(KEY_ONE + i) && hasW[i] && !camUp && loc != L_MC) { curW = i; reloadT = 0; gunUp = true; PlaySound(sPump); }
            { float wh = GetMouseWheelMove(); if (wh != 0 && !camUp && loc != L_MC) { int k = curW; for (int tries = 0; tries < 7; tries++) { k = (k + (wh > 0 ? 1 : 6)) % 7; if (hasW[k]) { curW = k; reloadT = 0; gunUp = true; PlaySound(sPump); break; } } } }
            if (loc == L_MC && gunUp && IsKeyPressed(KEY_Q)) { for (int tries = 0; tries < 7; tries++) { int k = (curW + 1 + tries) % 7; if (hasW[k]) { curW = k; reloadT = 0; PlaySound(sPump); break; } } }
            if (gunUp && !camUp) {
                const Weapon& cw = WEAPONS[curW];
                if (reloadT > 0) { reloadT -= dt; if (reloadT <= 0) { int need = cw.mag - magW[curW], tk = std::min(need, ammoRes[cw.ammoType]); magW[curW] += tk; ammoRes[cw.ammoType] -= tk; } }
                else if (IsKeyPressed(KEY_R) && magW[curW] < cw.mag && ammoRes[cw.ammoType] > 0) { reloadT = cw.reload; PlaySound(sPump); }
                bool trig = cw.autof ? IsMouseButtonDown(MOUSE_BUTTON_LEFT) : IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
                if (trig && fireCd <= 0 && reloadT <= 0) {
                    if (magW[curW] > 0) fireWeapon();
                    else if (ammoRes[cw.ammoType] > 0) { reloadT = cw.reload; PlaySound(sPump); }
                    else { PlaySound(sEmpty); fireCd = 0.4f; notify("Патроны кончились!", 2.0f); }
                }
            }
            if (loc == L_FARM) updateFarm(dt);
            if (loc == L_REALM) updateRealm(dt);
            updatePicks(); checkQuests();
            if (loc == L_MC) mcUpdateWorld(dt, sprinting);
            if (loc == L_FOREST || loc == L_MAZE || loc == L_CITY) updateNpcs(dt);
            if (loc == L_CITY) {
                cityT += dt;
                if (cityPhase == 0) {
                    if (cityT > 20 && !sirenOn) { sirenOn = true; SetSoundVolume(sSiren, 1.0f); PlaySound(sSiren); notify("Где-то воет сирена…", 4.0f); }
                    if (cityT >= 30) {
                        cityPhase = 1; cityFlash = 1.6f; sawBomb = true; hp -= 30; hurtT = 0.8f;
                        SetSoundVolume(sBoom, 1.0f); PlaySound(sBoom); SetSoundVolume(sThunder, 1.0f); PlaySound(sThunder);
                        for (auto& n : npcs) if (!n.dead) { n.dead = true; n.deadT = 0; }
                        notify("Ядерный взрыв. Небо стало багровым. Так всё и началось… Вернитесь к двери.", 8.0f);
                        if (hp <= 0) gameOver("УДАРНАЯ ВОЛНА", "Вы оказались слишком близко к эпицентру.");
                    }
                }
                if (cityFlash > 0) { cityFlash = fmaxf(0, cityFlash - dt * 0.5f); yaw += nz() * 0.004f * cityFlash; pitch += nz() * 0.003f * cityFlash; }
                if (cityPhase == 1) updateSnow(dt);
            }
            if (loc == L_STREET) {
                updateNpcs(dt); updateSnow(dt);
                alarmT -= dt; if (alarmT <= 0) { alarmT = 9 + frand() * 8; SetSoundVolume(sAlarm, Clamp(0.7f - Vector2Distance(Vector2{ pos.x, pos.z }, Vector2{ 74, -6 }) / 70.0f, 0.1f, 0.6f)); PlaySound(sAlarm); }
            }
            if (loc == L_STREET || loc == L_STAIRS) { boomT -= dt; if (boomT <= 0) { boomT = 20 + frand() * 25; SetSoundVolume(sBoom, loc == L_STREET ? 0.9f : 0.4f); PlaySound(sBoom); } }
            shotCd = fmaxf(0, shotCd - dt); flashAmt = fmaxf(0, flashAmt - dt * 2.2f);
            fovCur = Lerp(fovCur, camUp ? 42.0f : fovBase + (sprinting ? 9.0f : 0.0f), dt * 8.0f);
            if (camUp && shotCd <= 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) takePhoto();

            // tick sound
            int sec = (int)t;
            if (sec != lastSec) {
                lastSec = sec;
                float d = Vector3Distance(pos, Vector3{ 5.1f, 2.2f, -3.0f });
                SetSoundVolume(sTick1, Clamp(1.25f - d / 8.0f, 0.08f, 1.0f)); SetSoundVolume(sTick2, Clamp(1.25f - d / 8.0f, 0.08f, 1.0f));
                if (loc == L_FLAT) PlaySound(sec % 2 ? sTick1 : sTick2);
            }

            // guests arrive
            while (loc == L_FLAT && nextArr < arrivals.size() && gameMin >= arrivals[nextArr]) {
                waiting.push_back(makeGuest(day)); nextArr++; knockTimer = 0;
                notify("Кто-то стучит в дверь… Подойдите к двери и нажмите [E].", 5.0f);
            }
            if (loc == L_FLAT && !waiting.empty()) {
                waiting[0].patience -= dt;
                if (waiting[0].patience <= 0) { waiting.erase(waiting.begin()); notify("Стук затих. Кто-то ушёл в темноту…", 4.0f); }
            }
            if (loc == L_FLAT && !waiting.empty()) {
                knockTimer -= dt;
                if (knockTimer <= 0 && knocksLeft == 0) { knocksLeft = 4; knockGap = 0; knockTimer = 6 + frand() * 3; }
            }
            if (knocksLeft > 0) {
                knockGap -= dt;
                if (knockGap <= 0) { PlaySound(sKnock); doorShake = 0.3f; knocksLeft--; knockGap = 0.55f; }
            }
            doorShake = fmaxf(0, doorShake - dt);

            // anomalies
            if (loc == L_FLAT) {
            spawnT -= dt;
            if (spawnT <= 0) {
                spawnT = 35 + frand() * 35;
                if (flatAnoms() < 2 && gameMin < 19 * 60 + 30 && !(day == 1 && gameMin < 10 * 60)) spawnAnomaly();
            }
            for (size_t i = 0; i < anoms.size();) {
                anoms[i].life -= dt;
                if (anoms[i].life <= 0) {
                    anoms.erase(anoms.begin() + i);
                    sanity--; scareT = 1.2f; PlaySound(sScare);
                    notify("Вы чувствуете на себе чей-то взгляд… Рассудок слабеет.", 4.0f);
                    if (sanity <= 0) { st = ST_OVER; overTitle = "РАССУДОК ПОТЕРЯН"; overText = "Вы не успели сфотографировать аномалии. Они проникли в вашу голову. Больше вы не отличаете реальность от кошмара."; EnableCursor(); }
                } else i++;
            }
            }
            scareT = fmaxf(0, scareT - dt);

            // lightning
            nextLightning -= dt;
            if (nextLightning <= 0 && (loc == L_FLAT || loc == L_STAIRS || loc == L_STREET || loc == L_SHOP)) { lightning = 1.0f; nextLightning = 15 + frand() * 30; thunderDelay = 0.4f + frand() * 1.2f; }
            lightning = fmaxf(0, lightning - dt * 3.0f);
            if (thunderDelay > 0) { thunderDelay -= dt; if (thunderDelay <= 0) PlaySound(sThunder); }

            // interactions
            computePrompt();
            if (!camUp && IsKeyPressed(KEY_E)) {
                switch (promptAct) {
                case 1:
                    st = ST_DOOR; reply = "(Вы смотрите в глазок. Человек за дверью ждёт, не двигаясь.)"; nameKnown = false; smileT = 0; doorT = 0;
                    for (int q = 0; q < 4; q++) waiting[0].asked[q] = false;
                    break;
                case 2: PlaySound(sCreak); teleport(L_STAIRS, 22.0f, -4.4f, 3.14159f); floorNo = 7; gunUp = gunUp && false; break;
                case 3:
                    if (gameMin < NIGHT_START) notify("Ещё рано спать. Дождитесь вечера (после 19:00).", 3.0f);
                    else startNight();
                    break;
                case 4: st = ST_PC; pcSel = 0; pcMsg.clear(); break;
                case 5: PlaySound(sCreak); teleport(L_FLAT, 0.0f, -4.2f, 3.14159f); break;
                case 6:
                    gameMin += 12; teleport(L_STAIRS, 22.0f, 0.2f, 0.0f); floorNo = 1; blackT = 1.6f; stepSeq = 8; stepT = 0;
                    notify("Вы спускаетесь вниз… Первый этаж. Двери разбиты, в подъезде темно.", 4.0f);
                    break;
                case 7:
                    gameMin += 14; teleport(L_STAIRS, 22.0f, 0.2f, 0.0f); floorNo = 7; blackT = 1.6f; stepSeq = 10; stepT = 0;
                    notify("Вы поднимаетесь на седьмой этаж, тяжело дыша.", 3.0f);
                    break;
                case 8:
                    teleport(L_STREET, 42.2f, 0.0f, 1.5708f); spawnStreet(); gunUp = true; PlaySound(sPump);
                    notify("Улица. Идёт чёрный снег. Магазин слева по улице (зелёная вывеска). G — ружьё, R — перезарядка.", 7.0f);
                    break;
                case 9:
                    anoms.erase(std::remove_if(anoms.begin(), anoms.end(), [](const Anom& a) { return a.room == 4; }), anoms.end());
                    npcs.clear(); teleport(L_STAIRS, 22.0f, -4.2f, 3.14159f); floorNo = 1;
                    break;
                case 10: teleport(L_SHOP, 123.5f, 1.8f, 0.0f); break;
                case 11: teleport(L_STREET, 77.0f, -18.3f, 3.14159f); break;
                case 12:
                    if (gunUp) notify("Продавец: «Убери ружьё, или разговора не будет!»", 3.0f);
                    else { st = ST_SHOP; shopMsg = (day >= 6 && frand() < 0.5f) ? "Продавец почти не моргает. «Берите. Берите. Всё берите.»" : "Продавец: «Деньги вперёд. Цены растут каждый день.»"; }
                    break;
                case 13: {
                    Npc& n = npcs[promptIdx];
                    if (n.disguised) { n.disguised = false; n.hostile = true; n.hp = 60; scareT = 0.5f; PlaySound(sScare); notify("Он улыбается слишком широко… Это мутант!", 3.0f); }
                    else if (loc == L_CITY) { static const char* CL[6] = { "Какой чудесный день!", "Странно, сирену проверяют, что ли…", "Говорят, на западе что-то учения.", "Вы не отсюда? Одеты как-то странно.", "Не люблю, когда так тихо в небе.", "Закажу пиццу и посплю." }; notify(std::string("Горожанин: «") + CL[n.lineIdx % 6] + "»", 4.0f); }
                    else notify(std::string("Прохожий: «") + CIV_LINES[n.lineIdx] + "»", 5.0f);
                    break; }
                case 14: PlaySound(sWhisper); mcEnter(); notify("Мир кубов. Ломайте блоки (ЛКМ), стройте (ПКМ), I — инвентарь и крафт. Ночью выходят зомби — постройте дом и факелы!", 9.0f); break;
                case 15: PlaySound(sWhisper); if (mcReady) mcSave(); teleport(L_SHOP, 125.4f, -3.4f, -1.5708f); break;
                case 16: teleport(L_HOUSE, 284.0f, 2.0f, 0.0f); break;
                case 17: teleport(L_FARM, 246.0f, 4.8f, 3.14159f); pos.y = 4.1f; break;
                case 18:
                    if (!hasKey) notify("Подвал заперт. Ключ даст работа на ферме: 5 овец в загоне и 4 урожая моркови.", 5.0f);
                    else { PlaySound(sCreak); teleport(L_BASE, 303.0f, 2.0f, 0.0f); }
                    break;
                case 19: teleport(L_HOUSE, 284.0f, -1.9f, 3.14159f); break;
                case 20: PlaySound(sWhisper); spawnForest(); teleport(L_FOREST, 332.0f, 0.0f, 1.5708f); gunUp = true; notify("Светлый лес. Здесь бродят ОГРОМНЫЕ монстры. Найдите портал на востоке. G — ружьё.", 8.0f); break;
                case 21: npcs.clear(); mcEnter(); teleport(L_MC, CX0 + 8.5f, CZ0 + 5.5f, 3.14159f); pos.y = SPAWN_Y + 1 + 1.62f; break;
                case 22: PlaySound(sWhisper); spawnMaze(); teleport(L_MAZE, 423.5f, 0.0f, 1.5708f); notify("Лабиринт из кустов. Выход — к замку на востоке.", 7.0f); break;
                case 23: spawnForest(); teleport(L_FOREST, 426.0f, 0.0f, -1.5708f); break;
                case 24: npcs.clear(); teleport(L_CASTLE, 490.0f, 8.0f, 0.0f); notify("Замок. В конце зала — красная дверь.", 5.0f); break;
                case 25: spawnMaze(); teleport(L_MAZE, 468.0f, 0.0f, -1.5708f); break;
                case 26: PlaySound(sWhisper); spawnCity(); teleport(L_CITY, 60.0f, -1.5f, 0.0f); gunUp = false; notify("Наш город… таким, каким он был раньше. Солнце, люди, тишина.", 7.0f); break;
                case 27: npcs.clear(); cityPhase = 0; teleport(L_CASTLE, 490.0f, -8.0f, 3.14159f); break;
                case 28: {
                    Plot& pl = plots[promptIdx];
                    if (pl.state == 0) { pl.state = 1; pl.t = 16 + frand() * 8; notify("Вы посадили морковь.", 2.0f); PlaySound(sBlip); }
                    else if (pl.state == 2) { pl.state = 0; vegDone++; rations += 2; PlaySound(sCoin); notify(std::string("Урожай собран! +2 запаса. Урожай: ") + std::to_string(vegDone) + "/4", 3.0f); }
                    else notify("Ещё не созрело.", 2.0f);
                    break; }
                case 29: { Sheep& sh = sheep[promptIdx]; sh.follow = !sh.follow; PlaySound(sBleat); break; }
                case 40:
                    hasKey = true;
                    mcSave(); PlaySound(sWhisper); spawnForest(); teleport(L_FOREST, 332.0f, 0.0f, 1.5708f); gunUp = true;
                    notify("Портал открылся. Светлый лес. Здесь бродят ОГРОМНЫЕ монстры. Найдите портал на востоке. G — ружьё.", 8.0f);
                    break;
                case 30: PlaySound(sWhisper); realmIdx = 0; realmMax = std::max(realmMax, 0); generateRealm(); teleport(L_REALM, RX0 + 3.0f, 0.0f, 1.5708f); spawnRealm(); gunUp = true; notify("Красная дверь открылась. Дорога уходит в бесконечность. Идите вперёд — к следующей двери. Берегитесь орд!", 8.0f); break;
                case 31:
                    if (realmIdx == 0) { npcs.clear(); spawnCity(); teleport(L_CITY, 60.0f, -1.5f, 0.0f); }
                    else { realmIdx--; generateRealm(); teleport(L_REALM, RX0 + 256.0f, 0.0f, -1.5708f); spawnRealm(); }
                    break;
                case 32: PlaySound(sWhisper); realmIdx++; realmMax = std::max(realmMax, realmIdx); generateRealm(); teleport(L_REALM, RX0 + 3.0f, 0.0f, 1.5708f); spawnRealm(); gunUp = true;
                    notify(std::string("Мир ") + std::to_string(6 + realmIdx) + ": " + THEMES[realmIdx % 7].name, 5.0f); break;
                default: break;
                }
            }
        } else if (st == ST_DOOR) {
            doorT += dt;
            smileT = fmaxf(0, smileT - dt);
            Guest& g = waiting[0];
            for (int q = 0; q < 4; q++) if (IsKeyPressed(KEY_ONE + q)) {
                reply = g.ans[q]; g.asked[q] = true; if (q == 0) nameKnown = true; if (q == 3) smileT = 3.0f; PlaySound(sBlip);
            }
            if (IsKeyPressed(KEY_C)) { cctv = !cctv; PlaySound(sBlip); }
            if (IsKeyPressed(KEY_Y)) {
                Guest gg = g; gg.spot = (int)inside.size() % 6; inside.push_back(gg); waiting.erase(waiting.begin());
                PlaySound(sCreak); st = ST_PLAY; knocksLeft = 0;
                notify(std::string("Вы открываете дверь. ") + gg.name + " торопливо проходит на кухню.", 4.0f);
            }
            else if (IsKeyPressed(KEY_N)) {
                waiting.erase(waiting.begin()); st = ST_PLAY; knocksLeft = 0;
                notify("Вы отказываете. За дверью затихают шаги…", 4.0f);
            }
            else if (IsKeyPressed(KEY_ESCAPE)) st = ST_PLAY;
            if (cctv) tint = Vector3{ 0.75f, 1.05f, 0.8f };
        } else if (st == ST_SHOP) {
            if (IsKeyPressed(KEY_ESCAPE)) st = ST_PLAY;
            for (int i = 0; i < 7; i++) if (IsKeyPressed(KEY_ONE + i)) {
                int pr = priceOf(SHOP[i].price);
                if (money >= pr) {
                    money -= pr; PlaySound(sCoin);
                    if (SHOP[i].kind == 0) rations += SHOP[i].val; else if (SHOP[i].kind == 1) shells += SHOP[i].val; else if (SHOP[i].kind == 2) hp = std::min(100, hp + SHOP[i].val); else if (SHOP[i].kind == 3) giveWeapon(SHOP[i].val, false); else ammoRes[0] += SHOP[i].val;
                    shopMsg = std::string("Куплено: ") + SHOP[i].name;
                } else shopMsg = "Продавец: «Не хватает денег.»";
            }
        } else if (st == ST_PC) {
            if (IsKeyPressed(KEY_ESCAPE)) st = ST_PLAY;
            if (!photos.empty()) {
                if (IsKeyPressed(KEY_DOWN)) pcSel = (pcSel + 1) % (int)photos.size();
                if (IsKeyPressed(KEY_UP)) pcSel = (pcSel + (int)photos.size() - 1) % (int)photos.size();
                if (IsKeyPressed(KEY_ENTER)) {
                    int add = 20 + GetRandomValue(0, 60) * (1 + reports);
                    followers += add; reports++; int fee = 25 + GetRandomValue(0, 25); money += fee;
                    pcMsg = std::string("Опубликовано: «") + ANAME[photos[pcSel].type] + "». Читателей: +" + std::to_string(add) + ", гонорар: " + std::to_string(fee) + " руб.";
                    photos.erase(photos.begin() + pcSel); pcSel = 0; PlaySound(sBlip);
                }
            }
        } else if (st == ST_NIGHT) {
            nightT += dt;
            static int lastLine = -1;
            int li = (int)(nightT / 2.2f);
            if (nightT < 0.05f) lastLine = -1;
            if (li != lastLine && li < (int)nightLines.size()) {
                lastLine = li;
                const std::string& L = nightLines[li];
                if (L.find("Удар") != std::string::npos || L.find("не выдерж") != std::string::npos) PlaySound(sThump);
                if (L.find("вскрик") != std::string::npos || L.find("шаги") != std::string::npos) { PlaySound(sScare); }
            }
            glitch = (li < (int)nightLines.size() && nightLines[std::max(0, li)].find("вскрик") != std::string::npos) ? 0.8f : 0.0f;
            if (nightT > nightLines.size() * 2.2f + 1.0f && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE))) finishNight();
        } else if (st == ST_OVER || st == ST_END) {
            if (IsKeyPressed(KEY_ENTER)) st = ST_MENU;
        }

        // =================== RENDER (low-res target) ===================
        // lights
        Loc eloc = (st == ST_MENU) ? L_FLAT : loc;
        Vector3 lpos[5], lcol[5], ambV, fogCV; float fogKV;
        setupLights(eloc, t, lpos, lcol, ambV, fogKV, fogCV);
        Vector3 vp = pos;
        cam.position = pos; cam.target = Vector3Add(pos, fwdVec()); cam.fovy = fovCur;
        SetShaderValue(worldSh, lViewPos, &vp, SHADER_UNIFORM_VEC3);
        SetShaderValueV(worldSh, lLpos, lpos, SHADER_UNIFORM_VEC3, 5);
        SetShaderValueV(worldSh, lLcol, lcol, SHADER_UNIFORM_VEC3, 5);
        SetShaderValue(worldSh, lTime, &t, SHADER_UNIFORM_FLOAT);
        { float lu = lightning * (eloc == L_STREET ? 3.0f : 1.0f); SetShaderValue(worldSh, lLightning, &lu, SHADER_UNIFORM_FLOAT); }
        SetShaderValue(worldSh, lAmb, &ambV, SHADER_UNIFORM_VEC3); SetShaderValue(worldSh, lFogK, &fogKV, SHADER_UNIFORM_FLOAT); SetShaderValue(worldSh, lFogCol, &fogCV, SHADER_UNIFORM_VEC3);

        BeginTextureMode(rt);
        ClearBackground(skyCol);
        bool world3d = (st == ST_PLAY || st == ST_PAUSE || st == ST_PC || st == ST_MENU || st == ST_SHOP || st == ST_SETTINGS || st == ST_MCUI);
        if (st == ST_MENU) { cam.position = Vector3{ 0.5f, 1.5f, 2.6f }; cam.target = Vector3{ 3.0f, 1.2f, -3.0f }; cam.position = Vector3{ 1.6f, 1.5f, -1.4f }; cam.target = Vector3{ 4.0f, 1.0f, -3.6f }; cam.fovy = 70; vp = cam.position; SetShaderValue(worldSh, lViewPos, &vp, SHADER_UNIFORM_VEC3); }
        if (world3d) {
            BeginMode3D(cam);
            BeginShaderMode(worldSh);
            if (st == ST_MENU) drawFlat(t); else drawWorld(t);
            EndShaderMode();
            EndMode3D();
            if (st == ST_PLAY && camUp) drawViewfinder(t);
            if (st == ST_PLAY && gunUp && !camUp) drawGun(t);
            if (scareT > 0) drawScare(scareT / 1.2f);
        } else if (st == ST_DOOR) {
            drawPeep(waiting.empty() ? nullptr : &waiting[0], cctv, t, smileT);
        }
        EndTextureMode();

        // post params
        if (scareT > 0) glitch = fmaxf(glitch, scareT / 1.2f);
        if (sanity <= 1 && st == ST_PLAY && sinf(t * 2.0f) > 0.92f) glitch = fmaxf(glitch, 0.3f);
        flashPost = (st == ST_PLAY && camUp) ? flashAmt * flashAmt * 0.9f : 0.0f;
        if (lightning > 0.0f && st == ST_PLAY) flashPost = fmaxf(flashPost, lightning * (loc == L_STREET ? 0.2f : 0.06f));
        if (loc == L_CITY && cityFlash > 0 && st == ST_PLAY) flashPost = fmaxf(flashPost, fminf(1.0f, cityFlash));
        SetShaderValue(postSh, pTime, &t, SHADER_UNIFORM_FLOAT);
        SetShaderValue(postSh, pGlitch, &glitch, SHADER_UNIFORM_FLOAT);
        SetShaderValue(postSh, pFlash, &flashPost, SHADER_UNIFORM_FLOAT);
        SetShaderValue(postSh, pTint, &tint, SHADER_UNIFORM_VEC3);

        BeginDrawing();
        ClearBackground(BLACK);
        float scale = fminf((float)sw / RW, (float)sh / RH);
        Rectangle dst = { (sw - RW * scale) / 2, (sh - RH * scale) / 2, RW * scale, RH * scale };
        BeginShaderMode(postSh);
        DrawTexturePro(rt.texture, Rectangle{ 0, 0, (float)RW, -(float)RH }, dst, Vector2{ 0, 0 }, 0, WHITE);
        EndShaderMode();

        // =================== UI ===================
        drawHUD(sw, sh, fs);
        drawOnlineUI(sw, sh, fs, cam);
        if (st == ST_PLAY && !camUp && !promptTxt.empty()) TC(promptTxt, sw / 2.0f, sh * 0.72f, fs, Col(240, 230, 170));
        if (st == ST_PLAY) T("WASD — ходьба  Shift — бег  F — камера  G — ружьё  R — перезарядка  ЛКМ — снимок/выстрел  E — действие  Esc — пауза", 16, sh - fs * 1.6f, fs * 0.62f, Col(120, 120, 110));

        if (st == ST_MENU) {
            DrawRectangle(0, 0, sw, sh, Col(0, 0, 0, 140));
            TC("NIGHTWATCH PSX", sw / 2.0f, sh * 0.14f, fs * 3.4f, Col(210, 60, 50));
            TC("психологический хоррор о десяти днях в квартире", sw / 2.0f, sh * 0.14f + fs * 4.2f, fs * 1.0f, Col(190, 185, 170));
            float y = sh * 0.47f;
            const char* H[] = { "Открывай дверь только людям. Мутанты выдают себя: белые немигающие глаза,", "серая кожа, неестественная улыбка, дёрганые движения и монотонная речь.",
                                "Фотографируй аномалии камерой и публикуй снимки в блоге.", "Выходи на улицу за едой и патронами. Двери ведут в другие миры, а за ними — бесконечная дорога с ордами.",
                                "WASD — ходьба, Shift — бег, E — действие, F — камера, G — ружьё, R — перезарядка, ЛКМ — снимок/выстрел", "В дверях: 1-4 — вопросы, Y — впустить, N — отказать, C — глазок/камера" };
            for (auto& l : H) { TC(l, sw / 2.0f, y, fs * 0.85f, Col(190, 185, 170)); y += fs * 1.2f; }
            {
                const char* MO[2] = { "ОФЛАЙН  —  одиночная игра", "ОНЛАЙН  —  играть с друзьями" };
                for (int i = 0; i < 2; i++) TC(std::string(menuSel == i ? "> " : "  ") + MO[i] + (menuSel == i ? " <" : "  "), sw / 2.0f, sh * 0.795f + i * fs * 1.5f, fs * 1.25f, menuSel == i ? Col(255, 235, 150) : Col(170, 165, 150));
                TC("↑/↓ или 1/2 — выбор      ENTER — подтвердить      S — настройки      ESC — выход", sw / 2.0f, sh * 0.945f, fs * 0.85f, Col(150, 150, 140));
            }
        } else if (st == ST_INTRO) {
            DrawRectangle(0, 0, sw, sh, BLACK);
            float w = sw * 0.6f;
            float h = TW(INTRO[introIdx], 0, 0, w, fs * 1.5f, WHITE, false);
            TW(INTRO[introIdx], sw / 2 - w / 2, sh / 2 - h / 2, w, fs * 1.5f, Col(220, 215, 200));
            TC("ENTER — далее", sw / 2.0f, sh * 0.9f, fs * 0.9f, Col(120, 120, 110));
        } else if (st == ST_ONLINE) {
            DrawRectangle(0, 0, sw, sh, Col(6, 6, 9, 255));
            TC("ОНЛАЙН-РЕЖИМ", sw / 2.0f, sh * 0.08f, fs * 2.4f, Col(210, 60, 50));
            bool busy = net::status() == net::CONNECTING || oHostWait;
            if (oMode == 0) {
                const char* OP[3] = { "1.  НАЙТИ СЕРВЕР  (список, один клик)", "2.  ПОДКЛЮЧИТЬСЯ ПО АДРЕСУ", "3.  СОЗДАТЬ СВОЙ СЕРВЕР" };
                for (int i = 0; i < 3; i++) TC(OP[i], sw / 2.0f, sh * 0.30f + i * fs * 3.0f, fs * 1.4f, i == menuSel ? Col(255, 235, 150) : Col(160, 160, 150));
                TC("↑↓ / 1, 2, 3 — выбор      ENTER — далее      ESC — назад", sw / 2.0f, sh * 0.93f, fs * 0.85f, Col(150, 150, 140));
            } else if (oMode == 3) {
                TC("СПИСОК СЕРВЕРОВ", sw / 2.0f, sh * 0.16f, fs * 1.3f, Col(220, 215, 190));
                T(std::string("Ваш ник: ") + (oName.empty() ? "Игрок" : oName), sw * 0.12f, sh * 0.24f, fs * 0.9f, Col(190, 185, 160));
                int stt = slist::state(); const std::vector<slist::Entry>& L = slist::list();
                if (busy) TC("Подключение...", sw / 2.0f, sh * 0.5f, fs * 1.2f, Col(230, 220, 140));
                else if (stt == 1) TC("Ищу серверы...", sw / 2.0f, sh * 0.5f, fs * 1.2f, Col(230, 220, 140));
                else if (stt == 3) TW(slist::error(), sw * 0.2f, sh * 0.45f, sw * 0.6f, fs * 1.0f, Col(240, 100, 90));
                else if (L.empty()) TW("Серверов не найдено. Если друг уже запустил сервер, нажмите R через несколько секунд.", sw * 0.2f, sh * 0.45f, sw * 0.6f, fs * 1.0f, Col(190, 185, 170));
                else for (int i = 0; i < (int)L.size() && i < 10; i++) {
                    float y = sh * 0.32f + i * fs * 1.7f; bool sel = i == listSel;
                    if (sel) DrawRectangle((int)(sw * 0.1f), (int)(y - fs * 0.15f), (int)(sw * 0.8f), (int)(fs * 1.5f), Col(45, 40, 25, 255));
                    Color c = sel ? Col(255, 235, 150) : Col(200, 200, 190);
                    T(std::string(sel ? "> " : "  ") + L[i].name, sw * 0.12f, y, fs * 1.1f, c);
                    T(TextFormat("%d/%d игроков", L[i].players, L[i].maxp), sw * 0.50f, y, fs * 1.0f, c);
                    T(TextFormat("%d мс", L[i].ping), sw * 0.68f, y, fs * 1.0f, c);
                    if (L[i].vpn) T("нужен Radmin VPN", sw * 0.76f, y, fs * 0.8f, Col(230, 170, 90));
                }
                if (!oMsg.empty() && !busy) TW(oMsg, sw * 0.2f, sh * 0.84f, sw * 0.6f, fs * 0.95f, Col(240, 100, 90));
                TC("↑↓ — выбор      ENTER — играть      R — обновить      N — сменить ник      ESC — назад", sw / 2.0f, sh * 0.93f, fs * 0.8f, Col(150, 150, 140));
            } else {
                TC(oMode == 1 ? "ПОДКЛЮЧЕНИЕ К СЕРВЕРУ" : (oMode == 4 ? "ВАШ НИК" : "СОЗДАНИЕ СЕРВЕРА"), sw / 2.0f, sh * 0.16f, fs * 1.3f, Col(220, 215, 190));
                std::string* F[3]; const char* LB[3]; size_t LM[3]; int nf = formFields(F, LB, LM);
                for (int i = 0; i < nf; i++) {
                    float by = sh * 0.26f + i * fs * 3.0f; bool act = (i == oField);
                    T(LB[i], sw * 0.25f, by, fs * 0.8f, act ? Col(255, 235, 150) : Col(160, 160, 150));
                    DrawRectangle((int)(sw * 0.25f), (int)(by + fs * 1.0f), (int)(sw * 0.5f), (int)(fs * 1.5f), act ? Col(40, 40, 50, 255) : Col(22, 22, 28, 255));
                    std::string v = *F[i];
                    T(v + (act && !busy && fmodf(t, 1.0f) < 0.5f ? "_" : ""), sw * 0.25f + 10, by + fs * 1.2f, fs * 1.0f, WHITE);
                }
                float ty = sh * 0.26f + nf * fs * 3.0f + fs * 0.3f;
                if (busy) TC(oHostWait ? "Запуск сервера..." : "Подключение...", sw / 2.0f, ty, fs * 1.1f, Col(230, 220, 140));
                else if (!oMsg.empty()) TW(oMsg, sw * 0.2f, ty, sw * 0.6f, fs * 1.0f, Col(240, 100, 90));
                if (oMode == 2) TW("Сервер запустится прямо в игре, адрес появится вверху справа (F4 — копировать) — отдайте его друзьям. Игра сама подберёт способ: прямой IP (UPnP) или бесплатный туннель bore / pinggy / serveo — без регистрации и карты. Если друзья не заходят, нажмите F6 в игре.", sw * 0.2f, sh * 0.76f, sw * 0.6f, fs * 0.75f, Col(150, 150, 140));
                TC("TAB — другое поле      ENTER — далее      ESC — назад", sw / 2.0f, sh * 0.93f, fs * 0.85f, Col(150, 150, 140));
            }
        } else if (st == ST_MCUI) {
            mcUiDraw(sw, sh, fs);
        } else if (st == ST_SETTINGS) {
            DrawRectangle(0, 0, sw, sh, Col(0, 0, 0, 215));
            TC("НАСТРОЙКИ", sw / 2.0f, sh * 0.14f, fs * 2.2f, Col(220, 215, 190));
            const char* RN[5] = { "Чувствительность мыши", "Громкость", "Угол обзора (FOV)", "Звук дождя в квартире", "Инвертировать мышь по Y" };
            for (int r = 0; r < 5; r++) {
                std::string v;
                if (r == 0) v = TextFormat("%.1f", mouseSens); else if (r == 1) v = TextFormat("%d%%", (int)(masterVol * 100 + 0.5f)); else if (r == 2) v = TextFormat("%d", (int)fovBase);
                else if (r == 3) v = rainOn ? "вкл" : "выкл"; else v = invertY ? "вкл" : "выкл";
                Color c = r == setRow ? Col(255, 235, 150) : Col(190, 185, 170);
                float y = sh * 0.34f + r * fs * 1.9f;
                T(std::string(r == setRow ? "> " : "  ") + RN[r], sw * 0.25f, y, fs * 1.2f, c);
                T(std::string("< ") + v + " >", sw * 0.65f, y, fs * 1.2f, c);
            }
            TC("↑/↓ — выбор    ←/→ — изменить    Esc — назад (настройки сохраняются)", sw / 2.0f, sh * 0.88f, fs * 0.85f, Col(150, 150, 140));
        } else if (st == ST_PAUSE) {
            drawCentered("ПАУЗА", "Игра приостановлена.", "ESC — продолжить      S — настройки      M — звук дождя      Q — выйти в меню", sw, sh, fs, Col(220, 215, 190));
        } else if (st == ST_DOOR) {
            Guest& g = waiting[0];
            float bx = sw * 0.08f, bw = sw * 0.84f, by = sh * 0.66f;
            DrawRectangle((int)bx, (int)by, (int)bw, (int)(sh * 0.3f), Col(0, 0, 0, 190));
            T(nameKnown ? g.name : "Незнакомец за дверью", bx + 14, by + 8, fs * 0.95f, Col(230, 190, 120));
            TW(reply, bx + 14, by + 8 + fs * 1.3f, bw - 28, fs * 0.95f, Col(235, 232, 215));
            float oy = by + sh * 0.3f - fs * 2.0f;
            const char* Q[] = { "[1] Кто вы?", "[2] Откуда вы?", "[3] Что снаружи?", "[4] Улыбнитесь" };
            for (int q = 0; q < 4; q++) T(Q[q], bx + 14 + q * bw * 0.23f, oy, fs * 0.85f, g.asked[q] ? Col(130, 130, 120) : Col(220, 215, 190));
            T("[Y] Впустить", bx + 14, oy + fs * 1.1f, fs * 0.9f, Col(120, 220, 120));
            T("[N] Отказать", bx + 14 + bw * 0.23f, oy + fs * 1.1f, fs * 0.9f, Col(230, 100, 90));
            T(cctv ? "[C] Глазок" : "[C] Камера подъезда", bx + 14 + bw * 0.46f, oy + fs * 1.1f, fs * 0.85f, Col(180, 180, 170));
            T("[Esc] Отойти", bx + 14 + bw * 0.74f, oy + fs * 1.1f, fs * 0.85f, Col(150, 150, 140));
        } else if (st == ST_SHOP) {
            DrawRectangle((int)(sw * 0.1f), (int)(sh * 0.1f), (int)(sw * 0.8f), (int)(sh * 0.8f), Col(10, 8, 6, 230));
            TC("МАГАЗИН «24 ЧАСА»", sw / 2.0f, sh * 0.13f, fs * 1.8f, Col(120, 220, 130));
            float w = sw * 0.7f; TW(shopMsg, sw / 2 - w / 2, sh * 0.24f, w, fs * 0.95f, Col(230, 200, 150));
            float y = sh * 0.38f;
            for (int i = 0; i < 7; i++) {
                int pr = priceOf(SHOP[i].price);
                T(std::string("[") + std::to_string(i + 1) + "] " + SHOP[i].name, sw * 0.18f, y, fs, money >= pr ? Col(225, 220, 195) : Col(130, 120, 110));
                T(std::to_string(pr) + " руб.", sw * 0.7f, y, fs, Col(240, 210, 120));
                y += fs * 1.35f;
            }
            T(TextFormat("У вас: %d руб.   Запасы: %d   Дробь: %d+%d   Здоровье: %d", money, rations, loaded, shells, hp), sw * 0.18f, sh * 0.8f, fs * 0.9f, Col(190, 200, 190));
            TC("Каждый человек в квартире съедает 1 запас за ночь.   Esc — уйти", sw / 2.0f, sh * 0.85f, fs * 0.8f, Col(140, 140, 130));
        } else if (st == ST_PC) {
            DrawRectangle(0, 0, sw, sh, Col(8, 14, 28, 235));
            TC("БЛОГ  «Ночная смена»", sw / 2.0f, sh * 0.08f, fs * 1.8f, Col(120, 170, 255));
            TC(TextFormat("Репортажей: %d      Читателей: %d", reports, followers), sw / 2.0f, sh * 0.08f + fs * 2.4f, fs * 0.95f, Col(170, 190, 220));
            float y = sh * 0.3f;
            if (photos.empty()) TC("Нет снимков для публикации. Найдите аномалии и сфотографируйте их камерой [F].", sw / 2.0f, y, fs, Col(190, 190, 180));
            else {
                TC("Выберите снимок для публикации (↑/↓ — выбор, ENTER — опубликовать)", sw / 2.0f, y - fs * 1.8f, fs * 0.9f, Col(170, 190, 220));
                for (size_t i = 0; i < photos.size(); i++) {
                    bool s = (int)i == pcSel;
                    TC(std::string(s ? "> " : "  ") + "Снимок: " + ANAME[photos[i].type] + "  (день " + std::to_string(photos[i].day) + ")", sw / 2.0f, y, fs, s ? Col(255, 240, 160) : Col(190, 190, 180));
                    y += fs * 1.5f;
                }
            }
            if (!pcMsg.empty()) TC(pcMsg, sw / 2.0f, sh * 0.78f, fs * 0.95f, Col(120, 230, 140));
            TC("Esc — выйти из-за стола", sw / 2.0f, sh * 0.92f, fs * 0.85f, Col(120, 130, 150));
        } else if (st == ST_NIGHT) {
            DrawRectangle(0, 0, sw, sh, Col(0, 0, 0, 245));
            float y = sh * 0.2f;
            int shown = std::min((int)nightLines.size(), (int)(nightT / 2.2f) + 1);
            for (int i = 0; i < shown; i++) {
                float a = Clamp((nightT - i * 2.2f) / 1.0f, 0, 1);
                float w = sw * 0.7f;
                float h = TW(nightLines[i], 0, 0, w, fs * 1.2f, WHITE, false);
                TW(nightLines[i], sw / 2 - w / 2, y, w, fs * 1.2f, Col(215, 120 + (int)(60 * (1 - a)), 110 + (int)(50 * (1 - a)), (int)(255 * a)));
                y += h + fs * 0.7f;
            }
            if (nightT > nightLines.size() * 2.2f + 1.0f) TC("ENTER — продолжить", sw / 2.0f, sh * 0.9f, fs * 0.9f, Col(150, 150, 140));
        } else if (st == ST_OVER) {
            drawCentered(overTitle, overText + "   Вы продержались дней: " + std::to_string(day - 1) + ".", "ENTER — в меню", sw, sh, fs, Col(200, 40, 35));
        } else if (st == ST_END) {
            int alive = 0; for (auto& g : inside) if (g.alive && !g.mutant) alive++;
            std::string title, body;
            if (reports >= 7) { title = "ИСТИНА ВЫШЛА НАРУЖУ"; body = "Ваш блог разошёлся по уцелевшим сетям. Люди узнали, что творится в домах по ночам, и научились отличать своих от чужих. Когда пришли военные, вы вышли им навстречу с камерой в руках."; }
            else if (reports >= 3) { title = "ТИХИЕ ВЕСТИ"; body = "Часть читателей поверила вашим репортажам. Кто-то остался жив благодаря вашим снимкам. Но город всё равно молчит, а по ночам в вашей квартире всё ещё слышны шаги."; }
            else { title = "НИКТО НЕ ПОВЕРИЛ"; body = "Вы выжили десять дней, но ваш блог почти никто не прочёл. Снимки с аномалиями пылятся на жёстком диске. А из соседней комнаты кто-то снова смотрит на вас."; }
            if (sawBomb) body += "   Вы видели, как всё началось, — и это знание вас не отпускает.";
            body += "   Опубликовано репортажей: " + std::to_string(reports) + ". Выживших гостей: " + std::to_string(alive) + ".";
            drawCentered(title, body, "Вы пережили 10 дней.   ENTER — в меню", sw, sh, fs, Col(220, 215, 160));
        }
        if (st == ST_PLAY && IsKeyDown(KEY_TAB)) {
            DrawRectangle((int)(sw * 0.15f), (int)(sh * 0.1f), (int)(sw * 0.7f), (int)(sh * 0.8f), Col(0, 0, 0, 215));
            TC("КВЕСТЫ", sw / 2.0f, sh * 0.12f, fs * 1.6f, Col(220, 215, 190));
            for (int q = 0; q < 13; q++) {
                float y = sh * 0.2f + q * fs * 1.4f; int pg = std::min(questProg(q), QG[q]);
                T(std::string(questDone[q] ? "[x] " : "[ ] ") + QN[q] + " — " + QD[q], sw * 0.18f, y, fs * 0.85f, questDone[q] ? Col(120, 220, 130) : Col(220, 215, 190));
                T(questDone[q] ? std::string("награда получена") : (std::to_string(pg) + "/" + std::to_string(QG[q]) + "  (" + QR[q] + ")"), sw * 0.18f, y + fs * 0.75f, fs * 0.62f, Col(150, 150, 140));
            }
        }
        if (hurtT > 0) DrawRectangle(0, 0, sw, sh, Col(170, 0, 0, (int)(Clamp(hurtT * 1.2f, 0, 1) * 150)));
        if (blackT > 0) DrawRectangle(0, 0, sw, sh, Col(0, 0, 0, (int)(Clamp(blackT, 0, 1) * 255)));
        EndDrawing();
    }

    if (mcReady) mcSave();
    CloseAudioDevice();
    hostsrv::stop();
    CloseWindow();
    return 0;
}
