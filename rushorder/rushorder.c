/*
 * RUSH ORDER - 3rd-person food delivery in C + legacy OpenGL (Windows)
 *
 * Single file, zero dependencies: Win32 window + WGL context + fixed-function GL.
 * Build (MinGW-w64):  gcc rushorder.c -o rushorder.exe -O2 -mwindows -lopengl32 -lgdi32 -luser32
 * Build (MSVC):       cl /O2 rushorder.c user32.lib gdi32.lib opengl32.lib
 *
 * Main menu (Start / Controls / Exit / Reset data) -> Garage (pick vehicle, unlock with money,
 * buy per-vehicle upgrades) -> chase-camera delivery shift with traffic, pedestrians,
 * one-way streets and construction closures. Progress is saved to rushorder.sav.
 */
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <GL/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define PI 3.14159265f
#define TS 6.0f                 /* tile size in metres */
#define MW 30
#define MH 30
#define BANDW (7 * TS)          /* road band + block period */
#define WORLD (MW * TS)
#define DAY_LEN 180.0f
#define MAXORD 16
#define NR 6
#define NV 4
#define NU 4
#define NCAR 14
#define NPED 22
#define NCW 16
#define MARK_R 8.0f
#define MAGIC 0x52534F33u

/* ------------------------------------------------------------ utils */
static float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static float smooth(float a, float b, float x) { float t = clampf((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
static float wrapPI(float a) { while (a > PI) a -= 2 * PI; while (a < -PI) a += 2 * PI; return a; }
static unsigned rs = 1;
static unsigned rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static float rndf(void) { return (rnd() & 0xFFFFFF) / 16777216.0f; }
static int rndi(int n) { return (int)(rnd() % (unsigned)n); }
static int iabs(int a) { return a < 0 ? -a : a; }

/* ------------------------------------------------------------ globals */
static HWND hwnd; static HDC hdc; static HGLRC hrc;
static int winW = 1280, winH = 720, running = 1;
static unsigned char keys[256], pressed[256];
static float wheelDelta = 0;
static int mouseX, mouseY, mouseClick, mouseMoved;
static GLuint fontBase[3]; static int fontW[3];

enum { ST_MENU, ST_CONTROLS, ST_RESET, ST_GARAGE, ST_PLAY, ST_PAUSE, ST_SUMMARY };
static int state = ST_MENU;
static float gtime = 0;
static int uiSel, uiCount, uiPrevCount;
static char uiMsg[100]; static float uiMsgT;
static void goState(int s) { state = s; uiSel = 0; }

/* ------------------------------------------------------------ save data */
typedef struct { unsigned magic; int money, owned[NV], upg[NV][NU], lastVeh, totalDeliv, bestDay, days; } Save;
static Save sv;
static void saveGame(void) { FILE* f = fopen("rushorder.sav", "wb"); if (!f) return; fwrite(&sv, sizeof sv, 1, f); fclose(f); }
static void freshSave(void) { memset(&sv, 0, sizeof sv); sv.magic = MAGIC; sv.owned[0] = 1; }
static void loadGame(void)
{
    FILE* f = fopen("rushorder.sav", "rb"); Save t;
    freshSave();
    if (!f) return;
    if (fread(&t, sizeof t, 1, f) == 1 && t.magic == MAGIC) sv = t;
    fclose(f);
}

/* ------------------------------------------------------------ vehicles */
typedef struct { const char* name; const char* blurb; float maxv, accel, turn; int cap; float cool, rad; int price; float col[3]; float tier; } VType;
static const VType vt[NV] = {
    {"Bike",    "Nimble and cheap. Carries 1 order.",           13, 14, 2.6f, 1, 2.2f, 0.7f,   0, {0.85f, 0.20f, 0.20f}, 1.0f},
    {"Scooter", "Quick and agile. Carries 2 orders.",           17, 13, 2.3f, 2, 1.8f, 0.8f, 150, {0.20f, 0.70f, 0.65f}, 1.3f},
    {"Car",     "Fast, warm trunk. Carries 3 orders.",          24, 10, 1.8f, 3, 1.2f, 1.5f, 450, {0.95f, 0.75f, 0.15f}, 1.7f},
    {"Van",     "Big and steady. Carries 5 orders.",            20,  8, 1.4f, 5, 0.8f, 1.7f, 900, {0.30f, 0.50f, 0.90f}, 2.2f} };
static const char* upName[NU] = { "Engine", "Handling", "Thermal bag", "Bumper" };
static const char* upDesc[NU] = { "+8% speed and acceleration", "+10% steering", "-18% food cooling", "-25% crash damage" };
static const int upBase[NU] = { 70, 50, 60, 40 };
static int upCost(int v, int u, int lvl) { int c = (int)(upBase[u] * (lvl + 1) * vt[v].tier); return (c + 2) / 5 * 5; }

typedef struct { float maxv, accel, turn, cool, bump, rad; int cap; } Eff;
static Eff effStats(int v)
{
    Eff e;
    e.maxv = vt[v].maxv * (1 + 0.08f * sv.upg[v][0]); e.accel = vt[v].accel * (1 + 0.06f * sv.upg[v][0]);
    e.turn = vt[v].turn * (1 + 0.10f * sv.upg[v][1]); e.cool = vt[v].cool * (1 - 0.18f * sv.upg[v][2]);
    e.bump = 1 - 0.25f * sv.upg[v][3]; e.cap = vt[v].cap; e.rad = vt[v].rad;
    return e;
}

/* ------------------------------------------------------------ drawing primitives */
static void box(float x0, float y0, float z0, float x1, float y1, float z1, float r, float g, float b)
{
    glColor3f(r, g, b);
    glBegin(GL_QUADS);
    glNormal3f(0, 0, 1);  glVertex3f(x0, y0, z1); glVertex3f(x1, y0, z1); glVertex3f(x1, y1, z1); glVertex3f(x0, y1, z1);
    glNormal3f(0, 0, -1); glVertex3f(x1, y0, z0); glVertex3f(x0, y0, z0); glVertex3f(x0, y1, z0); glVertex3f(x1, y1, z0);
    glNormal3f(1, 0, 0);  glVertex3f(x1, y0, z1); glVertex3f(x1, y0, z0); glVertex3f(x1, y1, z0); glVertex3f(x1, y1, z1);
    glNormal3f(-1, 0, 0); glVertex3f(x0, y0, z0); glVertex3f(x0, y0, z1); glVertex3f(x0, y1, z1); glVertex3f(x0, y1, z0);
    glColor3f(r * 1.15f, g * 1.15f, b * 1.15f);
    glNormal3f(0, 1, 0);  glVertex3f(x0, y1, z1); glVertex3f(x1, y1, z1); glVertex3f(x1, y1, z0); glVertex3f(x0, y1, z0);
    glEnd();
}

static void cyl(float x, float y, float z, float rad, float h, int seg, float r, float g, float b)
{
    int i; glColor3f(r, g, b);
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i <= seg; i++) {
        float a = 2 * PI * i / seg, c = cosf(a), s = sinf(a);
        glNormal3f(c, 0, s); glVertex3f(x + c * rad, y, z + s * rad); glVertex3f(x + c * rad, y + h, z + s * rad);
    }
    glEnd();
    glBegin(GL_TRIANGLE_FAN);
    glNormal3f(0, 1, 0); glVertex3f(x, y + h, z);
    for (i = 0; i <= seg; i++) { float a = 2 * PI * i / seg; glVertex3f(x + cosf(a) * rad, y + h, z + sinf(a) * rad); }
    glEnd();
}

static void cylx(float x0, float x1, float y, float z, float rad, int seg, float r, float g, float b)
{
    int i; glColor3f(r, g, b);
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i <= seg; i++) {
        float a = 2 * PI * i / seg, c = cosf(a), s = sinf(a);
        glNormal3f(0, c, s); glVertex3f(x0, y + c * rad, z + s * rad); glVertex3f(x1, y + c * rad, z + s * rad);
    }
    glEnd();
    glBegin(GL_TRIANGLE_FAN);
    glNormal3f(1, 0, 0); glVertex3f(x1, y, z);
    for (i = 0; i <= seg; i++) { float a = 2 * PI * i / seg; glVertex3f(x1, y + cosf(a) * rad, z + sinf(a) * rad); }
    glEnd();
    glBegin(GL_TRIANGLE_FAN);
    glNormal3f(-1, 0, 0); glVertex3f(x0, y, z);
    for (i = 0; i <= seg; i++) { float a = 2 * PI * i / seg; glVertex3f(x0, y + cosf(a) * rad, z + sinf(a) * rad); }
    glEnd();
}

static void cone(float x, float y, float z, float rad, float h, int seg, float r, float g, float b)
{
    int i; glColor3f(r, g, b);
    glBegin(GL_TRIANGLE_FAN);
    glNormal3f(0, 1, 0); glVertex3f(x, y + h, z);
    for (i = 0; i <= seg; i++) {
        float a = 2 * PI * i / seg, c = cosf(a), s = sinf(a);
        glNormal3f(c * h, rad, s * h); glVertex3f(x + c * rad, y, z + s * rad);
    }
    glEnd();
}

static void sph(float x, float y, float z, float rad, int seg, float r, float g, float b)
{
    int i, j; glColor3f(r, g, b);
    for (j = 0; j < seg; j++) {
        float a0 = PI * j / seg - PI / 2, a1 = PI * (j + 1) / seg - PI / 2;
        glBegin(GL_QUAD_STRIP);
        for (i = 0; i <= seg * 2; i++) {
            float a = 2 * PI * i / (seg * 2), c = cosf(a), s = sinf(a);
            glNormal3f(c * cosf(a0), sinf(a0), s * cosf(a0)); glVertex3f(x + rad * c * cosf(a0), y + rad * sinf(a0), z + rad * s * cosf(a0));
            glNormal3f(c * cosf(a1), sinf(a1), s * cosf(a1)); glVertex3f(x + rad * c * cosf(a1), y + rad * sinf(a1), z + rad * s * cosf(a1));
        }
        glEnd();
    }
}

static void roof(float x0, float z0, float x1, float z1, float y0, float y1, float r, float g, float b)
{
    float cx = (x0 + x1) / 2, cz = (z0 + z1) / 2;
    glColor3f(r, g, b);
    glBegin(GL_TRIANGLES);
    glNormal3f(0, 0.8f, 1);  glVertex3f(x0, y0, z1); glVertex3f(x1, y0, z1); glVertex3f(cx, y1, cz);
    glNormal3f(0, 0.8f, -1); glVertex3f(x1, y0, z0); glVertex3f(x0, y0, z0); glVertex3f(cx, y1, cz);
    glNormal3f(1, 0.8f, 0);  glVertex3f(x1, y0, z0); glVertex3f(x1, y0, z1); glVertex3f(cx, y1, cz);
    glNormal3f(-1, 0.8f, 0); glVertex3f(x0, y0, z1); glVertex3f(x0, y0, z0); glVertex3f(cx, y1, cz);
    glEnd();
}

/* ------------------------------------------------------------ city map */
enum { K_ROAD, K_BUILD, K_PARK, K_REST, K_TREE };
typedef struct { unsigned char kind, col, roof; signed char fdx, fdz; float h; } Tile;
static Tile map[MH][MW];
typedef struct { int tx, tz; float mx, mz; } Place;
static Place houses[400], rests[NR];
static int nHouses, nRests;
static float lamps[80][2]; static int nLamps;
typedef struct { int horiz; float cx, cz; } Cw;
static Cw cws[NCW]; static int nCw;
static GLuint listGround, listBuild, listWin, listWinNight, listMini;

/* one-way streets: direction allowed along each road index (0 = two-way) */
static const int oneWayH[5] = { 0, 1, 0, -1, 0 };
static const int oneWayV[5] = { 0, -1, 0, 1, 0 };
/* construction closures this day: segment s of road r */
static int closedH[5][4], closedV[5][4];

static const float facade[8][3] = {
    {0.93f,0.80f,0.62f},{0.75f,0.85f,0.95f},{0.95f,0.72f,0.72f},{0.78f,0.90f,0.75f},
    {0.92f,0.88f,0.60f},{0.85f,0.75f,0.92f},{0.95f,0.85f,0.80f},{0.70f,0.82f,0.82f} };
static const float palette[8][3] = {
    {0.95f,0.30f,0.30f},{0.25f,0.65f,1.0f},{0.35f,0.85f,0.40f},{0.95f,0.80f,0.20f},
    {0.80f,0.40f,0.95f},{1.0f,0.55f,0.15f},{0.20f,0.90f,0.85f},{1.0f,0.50f,0.75f} };

static int inb(int x, int z) { return x >= 0 && z >= 0 && x < MW && z < MH; }
static int solidTile(int x, int z)
{
    int k;
    if (!inb(x, z)) return 1;
    k = map[z][x].kind;
    return k == K_BUILD || k == K_REST || k == K_TREE;
}
/* +1/-1 if the road tile is a one-way (non-intersection) street, else 0. horiz out: 1 if along x */
static int oneWayTile(int x, int z, int* horiz)
{
    if (!inb(x, z) || map[z][x].kind != K_ROAD) return 0;
    if ((z % 7) < 2 && (x % 7) >= 2) { *horiz = 1; return oneWayH[z / 7]; }
    if ((x % 7) < 2 && (z % 7) >= 2) { *horiz = 0; return oneWayV[x / 7]; }
    return 0;
}

static void genMap(void)
{
    static int cand[MH * MW][2];
    int nc = 0, x, z, i, attempt, minD = 9;
    static const int dx4[4] = { -1, 1, 0, 0 }, dz4[4] = { 0, 0, -1, 1 };
    static int ccand[40][3];
    int ncc = 0, r, s;
    rs = 20240607u;
    memset(map, 0, sizeof map);
    for (z = 0; z < MH; z++) for (x = 0; x < MW; x++) {
        Tile* t = &map[z][x];
        int bx, bz, lx, lz, park, edge;
        if ((x % 7) < 2 || (z % 7) < 2) { t->kind = K_ROAD; continue; }
        bx = x / 7; bz = z / 7; lx = x % 7 - 2; lz = z % 7 - 2;
        park = (bx == 1 && bz == 1) || (bx == 2 && bz == 2) || (bx == 3 && bz == 0);
        if (park) {
            t->kind = K_PARK;
            if (((x * 5 + z * 11) % 3) == 0 && !(lx == 2 || lz == 2)) t->kind = K_TREE;
            continue;
        }
        edge = (lx == 0 || lx == 4 || lz == 0 || lz == 4);
        t->kind = K_BUILD;
        t->col = (unsigned char)((bx * 3 + bz * 5 + rndi(2)) % 8);
        t->h = edge ? 7.0f + rndf() * 5.0f : 12.0f + rndf() * 14.0f;
        t->roof = (unsigned char)(edge && t->h < 9.5f && rndi(2));
        if (edge) {
            for (i = 0; i < 4; i++) {
                int nx = x + dx4[i], nz = z + dz4[i];
                if (inb(nx, nz) && ((nx % 7) < 2 || (nz % 7) < 2)) { t->fdx = (signed char)dx4[i]; t->fdz = (signed char)dz4[i]; break; }
            }
            if (t->fdx || t->fdz) { cand[nc][0] = x; cand[nc][1] = z; nc++; }
        }
    }
    nRests = 0;
    for (attempt = 0; nRests < NR && attempt < 6000; attempt++) {
        int c, ok = 1, k;
        if (attempt % 800 == 799) minD--;
        c = rndi(nc); x = cand[c][0]; z = cand[c][1];
        if (map[z][x].kind != K_BUILD) continue;
        for (k = 0; k < nRests; k++) if (iabs(rests[k].tx - x) + iabs(rests[k].tz - z) < minD) ok = 0;
        if (!ok) continue;
        map[z][x].kind = K_REST; map[z][x].h = 9.0f; map[z][x].roof = 0;
        rests[nRests].tx = x; rests[nRests].tz = z;
        rests[nRests].mx = (x + 0.5f + map[z][x].fdx) * TS; rests[nRests].mz = (z + 0.5f + map[z][x].fdz) * TS;
        nRests++;
    }
    nHouses = 0;
    for (i = 0; i < nc; i++) {
        x = cand[i][0]; z = cand[i][1];
        if (map[z][x].kind == K_BUILD && nHouses < 400) {
            houses[nHouses].tx = x; houses[nHouses].tz = z;
            houses[nHouses].mx = (x + 0.5f + map[z][x].fdx) * TS; houses[nHouses].mz = (z + 0.5f + map[z][x].fdz) * TS;
            nHouses++;
        }
    }
    nLamps = 0;
    for (z = 0; z < 4; z++) for (x = 0; x < 4; x++) {
        float x0 = (x * 7 + 2) * TS - 1.0f, x1 = (x * 7 + 7) * TS + 1.0f, z0 = (z * 7 + 2) * TS - 1.0f, z1 = (z * 7 + 7) * TS + 1.0f;
        lamps[nLamps][0] = x0; lamps[nLamps++][1] = z0; lamps[nLamps][0] = x1; lamps[nLamps++][1] = z0;
        lamps[nLamps][0] = x0; lamps[nLamps++][1] = z1; lamps[nLamps][0] = x1; lamps[nLamps++][1] = z1;
    }
    /* crosswalk candidates: mid-segment of every road */
    for (r = 0; r < 5; r++) for (s = 0; s < 4; s++) {
        ccand[ncc][0] = 1; ccand[ncc][1] = r; ccand[ncc][2] = s; ncc++;
        ccand[ncc][0] = 0; ccand[ncc][1] = r; ccand[ncc][2] = s; ncc++;
    }
    nCw = 0;
    while (nCw < NCW && ncc > 0) {
        int k = rndi(ncc);
        float mid = (7 * ccand[k][2] + 4.5f) * TS;
        cws[nCw].horiz = ccand[k][0];
        if (ccand[k][0]) { cws[nCw].cx = mid; cws[nCw].cz = ccand[k][1] * BANDW + TS; }
        else { cws[nCw].cx = ccand[k][1] * BANDW + TS; cws[nCw].cz = mid; }
        nCw++;
        ccand[k][0] = ccand[ncc - 1][0]; ccand[k][1] = ccand[ncc - 1][1]; ccand[k][2] = ccand[ncc - 1][2]; ncc--;
    }
}

static void arrowDecal(float cx, float cz, int dx, int dz)
{
    float fx = (float)dx, fz = (float)dz, rx = -fz, rz = fx;
    float L0 = -1.8f, L1 = 0.6f, sw = 0.25f;
    glVertex3f(cx + fx * L0 + rx * sw, 0.03f, cz + fz * L0 + rz * sw); glVertex3f(cx + fx * L1 + rx * sw, 0.03f, cz + fz * L1 + rz * sw);
    glVertex3f(cx + fx * L1 - rx * sw, 0.03f, cz + fz * L1 - rz * sw); glVertex3f(cx + fx * L0 - rx * sw, 0.03f, cz + fz * L0 - rz * sw);
    /* head as a degenerate quad (triangle) */
    glVertex3f(cx + fx * L1 + rx * 0.9f, 0.03f, cz + fz * L1 + rz * 0.9f); glVertex3f(cx + fx * 1.9f, 0.03f, cz + fz * 1.9f);
    glVertex3f(cx + fx * 1.9f, 0.03f, cz + fz * 1.9f); glVertex3f(cx + fx * L1 - rx * 0.9f, 0.03f, cz + fz * L1 - rz * 0.9f);
}

static unsigned hash3(int a, int b, int c) { return ((unsigned)a * 73856093u) ^ ((unsigned)b * 19349663u) ^ ((unsigned)c * 83492791u); }

static void buildLists(void)
{
    int x, z, i, s, r, k, l, o;
    listGround = glGenLists(1);
    glNewList(listGround, GL_COMPILE);
    glNormal3f(0, 1, 0);
    glBegin(GL_QUADS);
    glColor3f(0.30f, 0.50f, 0.28f);
    glVertex3f(-900, -0.05f, 900); glVertex3f(900, -0.05f, 900); glVertex3f(900, -0.05f, -900); glVertex3f(-900, -0.05f, -900);
    for (z = 0; z < MH; z++) for (x = 0; x < MW; x++) {
        float c = ((x + z) & 1) ? 0.02f : 0.0f, X = x * TS, Z = z * TS;
        switch (map[z][x].kind) {
        case K_ROAD: glColor3f(0.22f + c, 0.23f + c, 0.26f + c); break;
        case K_PARK: case K_TREE: glColor3f(0.30f + c, 0.62f + c, 0.30f + c); break;
        default: glColor3f(0.62f, 0.62f, 0.60f); break;
        }
        glVertex3f(X, 0, Z + TS); glVertex3f(X + TS, 0, Z + TS); glVertex3f(X + TS, 0, Z); glVertex3f(X, 0, Z);
    }
    glColor3f(0.92f, 0.85f, 0.5f); /* lane dashes */
    for (z = 0; z < MH; z++) for (x = 0; x < MW; x++) {
        float X = x * TS, Z = z * TS;
        if (map[z][x].kind != K_ROAD) continue;
        if (z % 7 == 1 && (x % 7) >= 2 && oneWayH[z / 7] == 0) {
            glVertex3f(X + 1.2f, 0.03f, Z + 0.12f); glVertex3f(X + 4.8f, 0.03f, Z + 0.12f);
            glVertex3f(X + 4.8f, 0.03f, Z - 0.12f); glVertex3f(X + 1.2f, 0.03f, Z - 0.12f);
        }
        if (x % 7 == 1 && (z % 7) >= 2 && oneWayV[x / 7] == 0) {
            glVertex3f(X + 0.12f, 0.03f, Z + 1.2f); glVertex3f(X + 0.12f, 0.03f, Z + 4.8f);
            glVertex3f(X - 0.12f, 0.03f, Z + 4.8f); glVertex3f(X - 0.12f, 0.03f, Z + 1.2f);
        }
    }
    glColor3f(0.95f, 0.95f, 0.95f); /* crosswalk zebra stripes */
    for (i = 0; i < nCw; i++) {
        for (k = 0; k < 10; k++) {
            float a = -6.0f + k * 1.2f + 0.2f, b2 = a + 0.7f;
            if (cws[i].horiz) {
                glVertex3f(cws[i].cx - 2.0f, 0.03f, cws[i].cz + b2); glVertex3f(cws[i].cx + 2.0f, 0.03f, cws[i].cz + b2);
                glVertex3f(cws[i].cx + 2.0f, 0.03f, cws[i].cz + a);  glVertex3f(cws[i].cx - 2.0f, 0.03f, cws[i].cz + a);
            } else {
                glVertex3f(cws[i].cx + a, 0.03f, cws[i].cz + 2.0f); glVertex3f(cws[i].cx + b2, 0.03f, cws[i].cz + 2.0f);
                glVertex3f(cws[i].cx + b2, 0.03f, cws[i].cz - 2.0f); glVertex3f(cws[i].cx + a, 0.03f, cws[i].cz - 2.0f);
            }
        }
    }
    glColor3f(0.9f, 0.9f, 0.9f); /* one-way arrows */
    for (r = 0; r < 5; r++) for (s = 0; s < 4; s++) for (o = 0; o < 2; o++) for (l = 0; l < 2; l++) {
        float off = o ? 4.2f : 0.8f, lane = l ? 9.0f : 3.0f;
        if (oneWayH[r]) arrowDecal((7 * s + 2 + off) * TS, r * BANDW + lane, oneWayH[r], 0);
        if (oneWayV[r]) arrowDecal(r * BANDW + lane, (7 * s + 2 + off) * TS, 0, oneWayV[r]);
    }
    glEnd();
    glEndList();

    listBuild = glGenLists(1);
    glNewList(listBuild, GL_COMPILE);
    for (z = 0; z < MH; z++) for (x = 0; x < MW; x++) {
        Tile* t = &map[z][x]; float X = x * TS, Z = z * TS;
        if (t->kind == K_BUILD) {
            const float* f = facade[t->col];
            box(X + 0.2f, 0, Z + 0.2f, X + TS - 0.2f, t->h, Z + TS - 0.2f, f[0], f[1], f[2]);
            if (t->roof) roof(X + 0.0f, Z + 0.0f, X + TS, Z + TS, t->h, t->h + 3.0f, 0.66f, 0.26f, 0.20f);
            else box(X + 1.0f, t->h, Z + 1.0f, X + 2.4f, t->h + 0.9f, Z + 2.4f, 0.55f, 0.55f, 0.58f);
        } else if (t->kind == K_REST) {
            box(X + 0.2f, 0, Z + 0.2f, X + TS - 0.2f, t->h, Z + TS - 0.2f, 0.90f, 0.35f, 0.25f);
            box(X + 1.5f, t->h, Z + 1.5f, X + 4.5f, t->h + 3.0f, Z + 4.5f, 1.0f, 0.85f, 0.2f);
            box(X + 2.3f, t->h + 3.0f, Z + 2.3f, X + 3.7f, t->h + 3.8f, Z + 3.7f, 1.0f, 1.0f, 1.0f);
            if (t->fdx > 0) box(X + TS - 0.2f, 3.4f, Z + 0.8f, X + TS + 2.0f, 3.8f, Z + TS - 0.8f, 0.95f, 0.95f, 0.95f);
            if (t->fdx < 0) box(X - 2.0f, 3.4f, Z + 0.8f, X + 0.2f, 3.8f, Z + TS - 0.8f, 0.95f, 0.95f, 0.95f);
            if (t->fdz > 0) box(X + 0.8f, 3.4f, Z + TS - 0.2f, X + TS - 0.8f, 3.8f, Z + TS + 2.0f, 0.95f, 0.95f, 0.95f);
            if (t->fdz < 0) box(X + 0.8f, 3.4f, Z - 2.0f, X + TS - 0.8f, 3.8f, Z + 0.2f, 0.95f, 0.95f, 0.95f);
        } else if (t->kind == K_TREE) {
            cyl(X + 3.0f, 0, Z + 3.0f, 0.4f, 3.0f, 8, 0.45f, 0.3f, 0.15f);
            cone(X + 3.0f, 2.2f, Z + 3.0f, 2.6f, 6.0f, 10, 0.18f, 0.50f, 0.20f);
            cone(X + 3.0f, 5.5f, Z + 3.0f, 2.0f, 4.5f, 10, 0.22f, 0.58f, 0.24f);
        }
    }
    for (i = 0; i < nLamps; i++) cyl(lamps[i][0], 0, lamps[i][1], 0.12f, 6.0f, 6, 0.3f, 0.3f, 0.33f);
    glEndList();

    /* window bands: day (lit by scene) and night (unlit, some windows glow) */
    listWin = glGenLists(1); listWinNight = glGenLists(1);
    glNewList(listWin, GL_COMPILE);
    for (z = 0; z < MH; z++) for (x = 0; x < MW; x++) if (map[z][x].kind == K_BUILD) {
        float X = x * TS, Z = z * TS, y; int b = 0;
        for (y = 2.2f; y < map[z][x].h - 2.0f; y += 3.6f, b++)
            box(X + 0.14f, y, Z + 0.14f, X + TS - 0.14f, y + 1.5f, Z + TS - 0.14f, 0.28f, 0.38f, 0.52f);
    }
    glEndList();
    glNewList(listWinNight, GL_COMPILE);
    for (z = 0; z < MH; z++) for (x = 0; x < MW; x++) if (map[z][x].kind == K_BUILD) {
        float X = x * TS, Z = z * TS, y; int b = 0;
        for (y = 2.2f; y < map[z][x].h - 2.0f; y += 3.6f, b++)
            if ((hash3(x, z, b) >> 4) % 100 < 45) box(X + 0.10f, y + 0.1f, Z + 0.10f, X + TS - 0.10f, y + 1.4f, Z + TS - 0.10f, 1.0f, 0.82f, 0.42f);
    }
    glEndList();

    listMini = glGenLists(1);
    glNewList(listMini, GL_COMPILE);
    glBegin(GL_QUADS);
    for (z = 0; z < MH; z++) for (x = 0; x < MW; x++) {
        int hz = 0, ow = oneWayTile(x, z, &hz);
        switch (map[z][x].kind) {
        case K_ROAD: if (ow) glColor3f(0.30f, 0.38f, 0.58f); else glColor3f(0.40f, 0.41f, 0.46f); break;
        case K_PARK: glColor3f(0.20f, 0.45f, 0.22f); break;
        case K_TREE: glColor3f(0.10f, 0.33f, 0.15f); break;
        case K_REST: glColor3f(0.85f, 0.30f, 0.20f); break;
        default: glColor3f(0.13f, 0.13f, 0.17f); break;
        }
        glVertex2f((float)x, (float)z); glVertex2f((float)x + 1.02f, (float)z);
        glVertex2f((float)x + 1.02f, (float)z + 1.02f); glVertex2f((float)x, (float)z + 1.02f);
    }
    glEnd();
    glEndList();
}

/* ------------------------------------------------------------ construction sites & solids */
typedef struct { float x0, z0, x1, z1; } Rect;
static Rect solids[32]; static int nSolids;
typedef struct { int horiz; float cx, cz; } Site;
static Site sites[8]; static int nSites;

static void addSolid(float x0, float z0, float x1, float z1)
{
    if (nSolids >= 32) return;
    solids[nSolids].x0 = x0; solids[nSolids].z0 = z0; solids[nSolids].x1 = x1; solids[nSolids].z1 = z1; nSolids++;
}

static int validDir(int kx, int kz, int dx, int dz);
/* every intersection reachable from some direction must offer at least one way onward */
static int closuresOK(void)
{
    static const int D[4][2] = { {1,0},{-1,0},{0,1},{0,-1} };
    int kx, kz, a;
    for (kz = 0; kz < 5; kz++) for (kx = 0; kx < 5; kx++) for (a = 0; a < 4; a++) {
        int dx = D[a][0], dz = D[a][1], fx = kx - dx, fz = kz - dz;
        if (fx < 0 || fx > 4 || fz < 0 || fz > 4) continue;       /* no road to arrive from this way */
        if (!validDir(fx, fz, dx, dz)) continue;                  /* closed / wrong-way: nobody arrives */
        if (!validDir(kx, kz, dx, dz) && !validDir(kx, kz, -dz, dx) && !validDir(kx, kz, dz, -dx)) return 0;
    }
    return 1;
}

static void genSites(int days)
{
    int tries, want = 2 + (days / 2 > 3 ? 3 : days / 2);
    memset(closedH, 0, sizeof closedH); memset(closedV, 0, sizeof closedV);
    nSites = nSolids = 0;
    for (tries = 0; nSites < want && tries < 300; tries++) {
        int horiz = rndi(2), r = 1 + rndi(3), s = rndi(4);
        int(*cl)[4] = horiz ? closedH : closedV;
        float off = rndi(2) ? 1.3f : 3.7f, u = (7 * s + 2 + off) * TS;
        Site* st;
        if (cl[r][s]) continue;
        cl[r][s] = 1;
        if (!closuresOK()) { cl[r][s] = 0; continue; }
        st = &sites[nSites++]; st->horiz = horiz;
        if (horiz) { st->cx = u; st->cz = r * BANDW + TS; addSolid(u - 0.9f, st->cz - TS, u + 0.9f, st->cz + TS); addSolid(u + 2.5f, st->cz - 4.5f, u + 5.5f, st->cz - 1.5f); }
        else { st->cx = r * BANDW + TS; st->cz = u; addSolid(st->cx - TS, u - 0.9f, st->cx + TS, u + 0.9f); addSolid(st->cx - 4.5f, u - 5.5f, st->cx - 1.5f, u - 2.5f); }
    }
}

/* ------------------------------------------------------------ collisions */
static int hitWorld(float x, float z, float r)
{
    int i, j, i0 = (int)floorf((x - r) / TS), i1 = (int)floorf((x + r) / TS), j0 = (int)floorf((z - r) / TS), j1 = (int)floorf((z + r) / TS);
    for (j = j0; j <= j1; j++) for (i = i0; i <= i1; i++) if (solidTile(i, j)) {
        float cx = clampf(x, i * TS, (i + 1) * TS), cz = clampf(z, j * TS, (j + 1) * TS), dx = x - cx, dz = z - cz;
        if (dx * dx + dz * dz < r * r) return 1;
    }
    for (i = 0; i < nSolids; i++) {
        float cx = clampf(x, solids[i].x0, solids[i].x1), cz = clampf(z, solids[i].z0, solids[i].z1), dx = x - cx, dz = z - cz;
        if (dx * dx + dz * dz < r * r) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------ orders / game state */
typedef struct { int active, state, rest, house, colorIdx; float age, patience, temp, intact, base; } Order; /* state 0 waiting, 1 carried */
static Order orders[MAXORD];

static int curVeh, gSel; static Eff ef;
static float px, pz, heading, vel, steerVis, wheelRot, camYaw, camDistCur = 10, camShake, crashCool, wrongT;
static int camMode = 1, playerActive, wrongWay;
static float dayT, spawnTimer;
static int dayEarn, dayTips, dayDeliv, dayExpired, dayLost, dayCold, dayFines, dayCrash, lastCall, hintSlow, hintFull;

typedef struct { char s[80]; float t, r, g, b; } Toast;
static Toast toasts[4]; static int nToasts;
static void toast(float r, float g, float b, const char* fmt, ...)
{
    va_list ap; Toast* t;
    if (nToasts == 4) { memmove(toasts, toasts + 1, sizeof(Toast) * 3); nToasts = 3; }
    t = &toasts[nToasts++]; t->r = r; t->g = g; t->b = b; t->t = 3.2f;
    va_start(ap, fmt); vsnprintf(t->s, sizeof t->s, fmt, ap); va_end(ap);
}
static void setMsg(const char* fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(uiMsg, sizeof uiMsg, fmt, ap); va_end(ap); uiMsgT = 3.0f;
}

static int countCarried(void) { int i, n = 0; for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1) n++; return n; }
static int countWaitingAt(int r) { int i, n = 0; for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 0 && orders[i].rest == r) n++; return n; }
static int countWaiting(void) { int i, n = 0; for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 0) n++; return n; }
static int newColorIdx(void)
{
    int used[8] = { 0 }, i;
    for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1 && orders[i].colorIdx >= 0) used[orders[i].colorIdx] = 1;
    for (i = 0; i < 8; i++) if (!used[i]) return i;
    return 0;
}

static void spawnOrder(void)
{
    int i, r, h = 0, d = 0, tries;
    for (i = 0; i < MAXORD; i++) if (!orders[i].active) break;
    if (i == MAXORD) return;
    r = rndi(nRests);
    for (tries = 0; tries < 40; tries++) {
        h = rndi(nHouses);
        d = iabs(houses[h].tx - rests[r].tx) + iabs(houses[h].tz - rests[r].tz);
        if (d >= 10) break;
    }
    orders[i].active = 1; orders[i].state = 0; orders[i].rest = r; orders[i].house = h;
    orders[i].age = 0; orders[i].patience = 60; orders[i].temp = 100; orders[i].intact = 100; orders[i].colorIdx = -1;
    orders[i].base = 10.0f + d * 1.5f;
    toast(1.0f, 0.8f, 0.3f, "New order at restaurant %c!", 'A' + r);
}

/* ------------------------------------------------------------ AI traffic & pedestrians */
typedef struct { float x, z, v, h, vmax, stall, wheel; int dx, dz, turn, bk, col, type; } Car;
static Car cars[NCAR];
static const float carCols[8][3] = { {0.8f,0.15f,0.15f},{0.15f,0.35f,0.8f},{0.9f,0.9f,0.9f},{0.15f,0.15f,0.18f},{0.2f,0.6f,0.3f},{0.85f,0.5f,0.15f},{0.6f,0.6f,0.65f},{0.55f,0.2f,0.6f} };
typedef struct { float x0, z0, x1, z1, p, wait, down, speed, len; int dir, col; } Ped;
static Ped peds[NPED];

static float laneOff(int dx, int dz) { return (dz > 0 || dx < 0) ? 0.5f * TS : 1.5f * TS; }
static int crossed(float a, float u0, float u1, int s) { return s > 0 ? (u0 < a && a <= u1) : (u1 <= a && a < u0); }

static int validDir(int kx, int kz, int dx, int dz)
{
    int nkx = kx + dx, nkz = kz + dz;
    if (nkx < 0 || nkx > 4 || nkz < 0 || nkz > 4) return 0;
    if (dx) { if (oneWayH[kz] && oneWayH[kz] != dx) return 0; if (closedH[kz][nkx < kx ? nkx : kx]) return 0; }
    else { if (oneWayV[kx] && oneWayV[kx] != dz) return 0; if (closedV[kx][nkz < kz ? nkz : kz]) return 0; }
    return 1;
}

static void carDecide(Car* c, int kx, int kz)
{
    int dirs[3][2]; float w[3] = { 3.0f, 1.5f, 1.5f }, tot = 0, rr; int i;
    dirs[0][0] = c->dx; dirs[0][1] = c->dz; dirs[1][0] = -c->dz; dirs[1][1] = c->dx; dirs[2][0] = c->dz; dirs[2][1] = -c->dx;
    for (i = 0; i < 3; i++) { if (!validDir(kx, kz, dirs[i][0], dirs[i][1])) w[i] = 0; tot += w[i]; }
    if (tot <= 0) { c->turn = 3; return; }
    rr = rndf() * tot;
    for (i = 0; i < 3; i++) { if (rr < w[i]) break; rr -= w[i]; }
    c->turn = i > 2 ? 0 : i;
}

static void initTraffic(void)
{
    int i, tries;
    for (i = 0; i < NCAR; i++) {
        Car* c = &cars[i]; memset(c, 0, sizeof *c);
        for (tries = 0; tries < 200; tries++) {
            int horiz = rndi(2), r = rndi(5), j, ok = 1; float u = 8 + rndf() * (WORLD - 16), dxp, dzp, loc;
            int dir = horiz ? oneWayH[r] : oneWayV[r], kb = (int)(u / BANDW);
            if (!dir) dir = rndi(2) ? 1 : -1;
            loc = u - kb * BANDW;
            if (kb > 3 || loc < 2 * TS + 1.0f) ok = 0;                          /* never spawn inside an intersection */
            else if (horiz ? closedH[r][kb] : closedV[r][kb]) ok = 0;          /* nor in a closed segment */
            if (horiz) { c->dx = dir; c->dz = 0; c->x = u; c->z = r * BANDW + laneOff(c->dx, c->dz); }
            else { c->dx = 0; c->dz = dir; c->z = u; c->x = r * BANDW + laneOff(c->dx, c->dz); }
            dxp = c->x - 90; dzp = c->z - 90;
            if (dxp * dxp + dzp * dzp < 30 * 30) ok = 0;
            for (j = 0; j < i; j++) { float a = cars[j].x - c->x, b = cars[j].z - c->z; if (a * a + b * b < 12 * 12) ok = 0; }
            if (ok) break;
        }
        c->h = atan2f((float)c->dx, (float)c->dz); c->vmax = 6 + rndf() * 5; c->turn = -1; c->col = rndi(8); c->type = rndi(5) == 0 ? 3 : 2;
        c->v = c->vmax;
    }
}

static void initPeds(void)
{
    int i;
    for (i = 0; i < NPED; i++) {
        Ped* p = &peds[i]; Cw* w = &cws[i % nCw]; float lat = ((i / nCw) ? 1.2f : -1.0f) + (rndf() - 0.5f) * 0.6f;
        memset(p, 0, sizeof *p);
        if (w->horiz) { p->x0 = p->x1 = w->cx + lat; p->z0 = w->cz - TS - 1.0f; p->z1 = w->cz + TS + 1.0f; }
        else { p->z0 = p->z1 = w->cz + lat; p->x0 = w->cx - TS - 1.0f; p->x1 = w->cx + TS + 1.0f; }
        p->len = sqrtf((p->x1 - p->x0) * (p->x1 - p->x0) + (p->z1 - p->z0) * (p->z1 - p->z0));
        p->p = rndf(); p->dir = rndi(2) ? 1 : -1; p->speed = 1.4f + rndf() * 0.8f; p->col = rndi(8);
    }
}

static void pedPos(const Ped* p, float* x, float* z) { *x = lerpf(p->x0, p->x1, p->p); *z = lerpf(p->z0, p->z1, p->p); }

static void updateCar(Car* c, int idx, float dt)
{
    float fx = (float)c->dx, fz = (float)c->dz, rx = -fz, rz = fx, ahead = 1e9f, tv, brakeD, step, u0, u1;
    int j, k, s, turned = 0;
    c->h += wrapPI(atan2f(fx, fz) - c->h) * clampf(dt * 8, 0, 1);
    c->wheel += c->v * dt * 150.0f;
    if (c->stall > 0) { c->stall -= dt; c->v = 0; return; }
    for (j = 0; j < NCAR; j++) if (j != idx) {
        float a = cars[j].x - c->x, b = cars[j].z - c->z, fd = a * fx + b * fz, ld = a * rx + b * rz;
        if (fd > 0 && fd < 22 && fabsf(ld) < 2.3f && ((cars[j].dx == c->dx && cars[j].dz == c->dz) || cars[j].stall > 0)) { float g = fd - 4.2f; if (g < ahead) ahead = g; }
    }
    if (playerActive) {
        float a = px - c->x, b = pz - c->z, fd = a * fx + b * fz, ld = a * rx + b * rz;
        if (fd > 0 && fd < 24 && fabsf(ld) < 2.0f + ef.rad) { float g = fd - 2.4f - ef.rad; if (g < ahead) ahead = g; }
    }
    for (j = 0; j < NPED; j++) if (peds[j].down <= 0) {
        float x, z, a, b, fd, ld; pedPos(&peds[j], &x, &z); a = x - c->x; b = z - c->z; fd = a * fx + b * fz; ld = a * rx + b * rz;
        if (fd > 0 && fd < 20 && fabsf(ld) < 2.4f) { float g = fd - 3.2f; if (g < ahead) ahead = g; }
    }
    tv = c->vmax; brakeD = 4.0f + c->v * 0.9f;
    if (ahead < 1.0f) tv = 0; else if (ahead < brakeD) tv = c->vmax * (ahead - 1.0f) / (brakeD - 1.0f);
    c->v += (tv - c->v) * clampf(dt * (tv < c->v ? 4.0f : 1.2f), 0, 1);
    step = c->v * dt; s = c->dx + c->dz;
    u0 = c->dx ? c->x : c->z; u1 = u0 + s * step;
    for (k = 0; k < 5 && !turned; k++) {
        float bs = k * BANDW, entry = s > 0 ? bs : bs + 2 * TS;
        if (crossed(entry, u0, u1, s)) {
            int kx, kz;
            if (c->dx) { kx = k; kz = clampi((int)(c->z / BANDW), 0, 4); } else { kz = k; kx = clampi((int)(c->x / BANDW), 0, 4); }
            c->bk = k; carDecide(c, kx, kz);
            if (c->turn == 3) {
                c->dx = -c->dx; c->dz = -c->dz;
                if (c->dx) c->z = kz * BANDW + laneOff(c->dx, c->dz); else c->x = kx * BANDW + laneOff(c->dx, c->dz);
                c->turn = -1; turned = 1; break;
            }
        }
        if ((c->turn == 1 || c->turn == 2) && c->bk == k) {
            int ndx = c->turn == 1 ? -c->dz : c->dz, ndz = c->turn == 1 ? c->dx : -c->dx;
            float tp = bs + laneOff(ndx, ndz);
            if (crossed(tp, u0, u1, s)) {
                if (c->dx) c->x = tp; else c->z = tp;
                c->dx = ndx; c->dz = ndz; c->turn = -1; turned = 1;
            }
        }
    }
    if (!turned) { if (c->dx) c->x = u1; else c->z = u1; }
    if (c->x < 1.5f || c->x > WORLD - 1.5f || c->z < 1.5f || c->z > WORLD - 1.5f) {
        int kx = clampi((int)(c->x / BANDW), 0, 4), kz = clampi((int)(c->z / BANDW), 0, 4);
        c->x = clampf(c->x, 2, WORLD - 2); c->z = clampf(c->z, 2, WORLD - 2);
        c->dx = -c->dx; c->dz = -c->dz; c->turn = -1;
        if (c->dx) c->z = kz * BANDW + laneOff(c->dx, c->dz); else c->x = kx * BANDW + laneOff(c->dx, c->dz);
    }
}

static void updatePeds(float dt)
{
    int i;
    for (i = 0; i < NPED; i++) {
        Ped* p = &peds[i];
        if (p->down > 0) { p->down -= dt; if (p->down <= 0) { p->p = 0; p->dir = 1; p->wait = 1.0f; } continue; }
        if (p->wait > 0) { p->wait -= dt; continue; }
        p->p += p->dir * p->speed / p->len * dt;
        if (p->p >= 1) { p->p = 1; p->dir = -1; p->wait = 1.0f + rndf() * 2.5f; }
        else if (p->p <= 0) { p->p = 0; p->dir = 1; p->wait = 1.0f + rndf() * 2.5f; }
    }
}

static void updateWorld(float dt)
{
    int i;
    for (i = 0; i < NCAR; i++) updateCar(&cars[i], i, dt);
    updatePeds(dt);
}

/* ------------------------------------------------------------ game flow */
static void startDay(void)
{
    dayT = 0; dayEarn = dayTips = dayDeliv = dayExpired = dayLost = dayCold = dayFines = dayCrash = lastCall = 0;
    memset(orders, 0, sizeof orders); nToasts = 0;
    rs = (unsigned)GetTickCount() | 1u;
    genSites(sv.days);
    initTraffic(); initPeds();
    curVeh = gSel; ef = effStats(curVeh); sv.lastVeh = curVeh;
    px = 90; pz = 90; heading = PI * 0.5f; vel = 0; steerVis = 0; camYaw = heading; camDistCur = 10; camShake = crashCool = wrongT = 0; wrongWay = 0;
    spawnTimer = 4.0f; playerActive = 1;
    spawnOrder(); spawnOrder();
    goState(ST_PLAY);
}

static void endDay(void)
{
    int i;
    for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1) dayLost++;
    memset(orders, 0, sizeof orders);
    sv.days++; sv.totalDeliv += dayDeliv; if (dayEarn > sv.bestDay) sv.bestDay = dayEarn;
    saveGame(); vel = 0; playerActive = 0;
    goState(ST_SUMMARY);
}

static void deliver(Order* o)
{
    float base = o->base, tip = 0; int pay, tp;
    if (o->temp <= 0.5f) { base *= 0.5f; dayCold++; } else tip = o->base * 0.7f * (o->temp / 100.0f) * (o->intact / 100.0f);
    if (o->intact < 30.0f) base *= 0.6f;
    pay = (int)(base + 0.5f); tp = (int)(tip + 0.5f);
    sv.money += pay + tp; dayEarn += pay + tp; dayTips += tp; dayDeliv++;
    if (o->intact < 30.0f) toast(1.0f, 0.6f, 0.4f, "Squashed order... +$%d", pay + tp);
    else if (o->temp <= 0.5f) toast(0.6f, 0.7f, 1.0f, "Cold food... +$%d", pay);
    else toast(0.4f, 1.0f, 0.5f, "Delivered! +$%d  (tip $%d)", pay + tp, tp);
    o->active = 0; saveGame();
}

static void crash(float impact)
{
    int i, hit = 0; float dmg;
    if (impact < 5.0f || crashCool > 0) return;
    crashCool = 0.4f; camShake = clampf(impact / 14.0f, 0.2f, 1.0f); dayCrash++;
    dmg = clampf(impact - 4.0f, 0, 40) * 1.7f * ef.bump;
    for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1) { orders[i].intact = clampf(orders[i].intact - dmg, 0, 100); hit = 1; }
    toast(1.0f, 0.5f, 0.3f, hit ? "Crash! Your food got shaken up" : "Crash!");
}

static void updateCamera(float dt)
{
    static const float dists[3] = { 7.0f, 10.5f, 15.0f };
    float want = dists[camMode], fx, fz, ex, ez, d;
    camYaw += wrapPI(heading - camYaw) * clampf(5 * dt, 0, 1);
    fx = sinf(camYaw); fz = cosf(camYaw);
    for (d = want; d > 2.5f; d -= 0.6f) {
        ex = px - fx * d; ez = pz - fz * d;
        if (!solidTile((int)floorf(ex / TS), (int)floorf(ez / TS))) break;
    }
    if (d < 2.5f) d = 2.5f;
    camDistCur += (d - camDistCur) * clampf(8 * dt, 0, 1);
    if (camShake > 0) camShake = camShake - dt * 2.2f < 0 ? 0 : camShake - dt * 2.2f;
}

static void updatePlay(float dt)
{
    float thr, st, surf, lim, nx, nz, brk;
    int i, j, r, carried, tx, tz, hz = 0, ow;

    dayT += dt;
    if (dayT >= DAY_LEN) { endDay(); return; }
    if (!lastCall && dayT > DAY_LEN - 25) { lastCall = 1; toast(1, 0.5f, 0.3f, "Last orders! Finish your deliveries!"); }
    if (crashCool > 0) crashCool -= dt;
    if (dayT < DAY_LEN - 25) {
        spawnTimer -= dt;
        if (spawnTimer <= 0 && countWaiting() < 6) {
            float iv = 9.0f - 0.4f * sv.days; if (iv < 4.0f) iv = 4.0f;
            spawnOrder(); spawnTimer = iv * (0.7f + 0.6f * rndf());
        }
    }
    for (i = 0; i < MAXORD; i++) {
        Order* o = &orders[i];
        if (!o->active) continue;
        if (o->state == 0) { o->age += dt; if (o->age > o->patience) { o->active = 0; dayExpired++; toast(1, 0.4f, 0.4f, "An order at %c expired!", 'A' + o->rest); } }
        else { o->temp -= ef.cool * dt; if (o->temp < 0) o->temp = 0; }
    }

    /* driving */
    thr = (float)((keys['W'] || keys[VK_UP]) ? 1 : 0) - (float)((keys['S'] || keys[VK_DOWN]) ? 1 : 0);
    st = (float)((keys['A'] || keys[VK_LEFT]) ? 1 : 0) - (float)((keys['D'] || keys[VK_RIGHT]) ? 1 : 0);
    brk = keys[VK_SPACE] ? 1.0f : 0.0f;
    tx = (int)floorf(px / TS); tz = (int)floorf(pz / TS);
    surf = (inb(tx, tz) && map[tz][tx].kind == K_PARK) ? 0.55f : 1.0f;
    if (thr > 0) { if (vel < 0) vel += 24 * dt; else vel += ef.accel * dt; }
    else if (thr < 0) { if (vel > 0) vel -= 24 * dt; else vel -= ef.accel * 0.6f * dt; }
    else { float d = 5 * dt; if (fabsf(vel) <= d) vel = 0; else vel -= (vel > 0 ? d : -d); }
    if (brk > 0) { float d = 32 * dt; if (fabsf(vel) <= d) vel = 0; else vel -= (vel > 0 ? d : -d); }
    lim = ef.maxv * surf;
    if (vel > lim) { vel -= 14 * dt; if (vel < lim) vel = lim; }
    if (vel < -ef.maxv * 0.35f) vel = -ef.maxv * 0.35f;
    heading += st * ef.turn * clampf(vel / 5.0f, -1, 1) * lerpf(1.0f, 0.55f, clampf(fabsf(vel) / ef.maxv, 0, 1)) * (1.0f + 0.35f * brk) * dt;
    steerVis += (st - steerVis) * clampf(8 * dt, 0, 1);
    wheelRot += vel * dt / 0.4f * 57.2958f;

    nx = px + sinf(heading) * vel * dt;
    if (!hitWorld(nx, pz, ef.rad)) px = nx; else { crash(fabsf(vel)); vel -= vel * clampf(7 * dt, 0, 1); }
    nz = pz + cosf(heading) * vel * dt;
    if (!hitWorld(px, nz, ef.rad)) pz = nz; else { crash(fabsf(vel)); vel -= vel * clampf(7 * dt, 0, 1); }

    updateWorld(dt);

    /* player vs traffic */
    for (i = 0; i < NCAR; i++) {
        Car* c = &cars[i]; float ax = c->x - c->dx * 1.1f, az = c->z - c->dz * 1.1f, t, qx, qz, dx, dz, dist;
        t = clampf((px - ax) * c->dx + (pz - az) * c->dz, 0, 2.2f); qx = ax + c->dx * t; qz = az + c->dz * t;
        dx = px - qx; dz = pz - qz; dist = sqrtf(dx * dx + dz * dz);
        if (dist < ef.rad + 1.0f) {
            float pen = ef.rad + 1.0f - dist, nxn = dist > 0.001f ? dx / dist : 1, nzn = dist > 0.001f ? dz / dist : 0;
            float cx2 = px + nxn * pen, cz2 = pz + nzn * pen;
            if (!hitWorld(cx2, cz2, ef.rad)) { px = cx2; pz = cz2; }
            crash(fabsf(vel) + c->v * 0.5f); vel *= 0.35f; c->stall = 1.6f;
        }
    }
    /* player vs pedestrians */
    for (j = 0; j < NPED; j++) if (peds[j].down <= 0) {
        float x, z, dx, dz; pedPos(&peds[j], &x, &z); dx = px - x; dz = pz - z;
        if (dx * dx + dz * dz < (ef.rad + 0.45f) * (ef.rad + 0.45f) && fabsf(vel) > 1.0f) {
            int fine = sv.money >= 40 ? 40 : sv.money;
            peds[j].down = 4.0f; sv.money -= fine; dayFines += fine; vel *= 0.5f; camShake = 1.0f;
            for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1) orders[i].intact = clampf(orders[i].intact - 35 * ef.bump, 0, 100);
            toast(1.0f, 0.3f, 0.3f, "You hit a pedestrian! Fine $%d", fine);
        }
    }

    /* one-way check */
    wrongWay = 0;
    ow = oneWayTile(tx, tz, &hz);
    if (ow) {
        float vx = sinf(heading) * vel, vz = cosf(heading) * vel;
        if ((hz && vx * ow < -3.0f) || (!hz && vz * ow < -3.0f)) wrongWay = 1;
    }
    if (wrongWay) {
        if (wrongT <= 0) toast(1.0f, 0.4f, 0.2f, "Wrong way! One-way street!");
        wrongT += dt;
        if (wrongT > 1.5f) { int fine = sv.money >= 5 ? 5 : sv.money; sv.money -= fine; dayFines += fine; wrongT = 0.001f; }
    } else wrongT = 0;

    /* pickups */
    hintSlow = hintFull = 0;
    carried = countCarried();
    for (r = 0; r < nRests; r++) {
        float dx = px - rests[r].mx, dz = pz - rests[r].mz;
        if (dx * dx + dz * dz < MARK_R * MARK_R && countWaitingAt(r) > 0) {
            if (carried >= ef.cap) { hintFull = 1; continue; }
            if (fabsf(vel) > 7.0f) { hintSlow = 1; continue; }
            while (carried < ef.cap) {
                int best = -1; float ba = -1;
                for (i = 0; i < MAXORD; i++)
                    if (orders[i].active && orders[i].state == 0 && orders[i].rest == r && orders[i].age > ba) { ba = orders[i].age; best = i; }
                if (best < 0) break;
                orders[best].state = 1; orders[best].colorIdx = newColorIdx(); orders[best].temp = 100; orders[best].intact = 100;
                carried++;
                toast(1, 0.9f, 0.5f, "Picked up an order (%d/%d)", carried, ef.cap);
            }
        }
    }
    for (i = 0; i < MAXORD; i++) {
        Order* o = &orders[i];
        if (o->active && o->state == 1) {
            float dx = px - houses[o->house].mx, dz = pz - houses[o->house].mz;
            if (dx * dx + dz * dz < MARK_R * MARK_R) { if (fabsf(vel) > 7.0f) hintSlow = 1; else deliver(o); }
        }
    }
    updateCamera(dt);
}

static void updateToasts(float dt)
{
    int i;
    for (i = 0; i < nToasts; i++) toasts[i].t -= dt;
    while (nToasts > 0 && toasts[0].t <= 0) { memmove(toasts, toasts + 1, sizeof(Toast) * (nToasts - 1)); nToasts--; }
    if (uiMsgT > 0) { uiMsgT -= dt; if (uiMsgT <= 0) uiMsg[0] = 0; }
}

#ifndef FD_TEST
static int fullscreen = 0;
static void toggleFullscreen(void)
{
    static RECT saved; static LONG savedStyle;
    if (!fullscreen) {
        savedStyle = GetWindowLongA(hwnd, GWL_STYLE); GetWindowRect(hwnd, &saved);
        SetWindowLongA(hwnd, GWL_STYLE, savedStyle & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(hwnd, HWND_TOP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        fullscreen = 1;
    } else {
        SetWindowLongA(hwnd, GWL_STYLE, savedStyle);
        SetWindowPos(hwnd, HWND_TOP, saved.left, saved.top, saved.right - saved.left, saved.bottom - saved.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        fullscreen = 0;
    }
}
#else
static void toggleFullscreen(void) {}
#endif

static void update(float dt)
{
    gtime += dt;
    if (wheelDelta != 0) { if (state == ST_PLAY) camMode = clampi(camMode + (wheelDelta < 0 ? 1 : -1), 0, 2); wheelDelta = 0; }
    updateToasts(dt);
    if (pressed[VK_F11]) toggleFullscreen();

    /* menu navigation (activation happens inside button()) */
    if (state != ST_PLAY && uiPrevCount > 0) {
        if (pressed[VK_DOWN] || pressed['S']) uiSel = (uiSel + 1) % uiPrevCount;
        if (pressed[VK_UP] || pressed['W']) uiSel = (uiSel + uiPrevCount - 1) % uiPrevCount;
    }
    switch (state) {
    case ST_MENU: case ST_CONTROLS: case ST_RESET: case ST_SUMMARY:
        updateWorld(dt);
        if (pressed[VK_ESCAPE]) { if (state == ST_CONTROLS || state == ST_RESET) goState(ST_MENU); }
        break;
    case ST_GARAGE:
        if (pressed[VK_LEFT] || pressed['A']) gSel = (gSel + NV - 1) % NV;
        if (pressed[VK_RIGHT] || pressed['D']) gSel = (gSel + 1) % NV;
        if (pressed[VK_ESCAPE]) goState(ST_MENU);
        break;
    case ST_PLAY:
        updatePlay(dt);
        if (pressed['C']) camMode = (camMode + 1) % 3;
        if (pressed['P'] || pressed[VK_ESCAPE]) goState(ST_PAUSE);
        break;
    case ST_PAUSE:
        if (pressed['P'] || pressed[VK_ESCAPE]) goState(ST_PLAY);
        break;
    }
}

/* ------------------------------------------------------------ vehicle models */
static void wheel(float x, float y, float z, float rad, float w, float rot)
{
    glPushMatrix(); glTranslatef(x, y, z); glRotatef(rot, 1, 0, 0);
    cylx(-w / 2, w / 2, 0, 0, rad, 12, 0.10f, 0.10f, 0.11f);
    box(-w / 2 - 0.01f, -rad * 0.15f, -rad * 0.85f, w / 2 + 0.01f, rad * 0.15f, rad * 0.85f, 0.55f, 0.55f, 0.58f);
    glPopMatrix();
}

/* cc/nc: cargo colours (nc<0: no cargo rack at all) */
static void drawVehModel(int type, const float* bc, float x, float z, float h, float roll, float wr, const float cc[][3], int nc)
{
    float dk = 0.12f; int i;
#define CG(k) ((k) < nc ? cc[k][0] : 0.30f), ((k) < nc ? cc[k][1] : 0.30f), ((k) < nc ? cc[k][2] : 0.32f)
    glPushMatrix();
    glTranslatef(x, 0, z); glRotatef(h * 180.0f / PI, 0, 1, 0); glRotatef(roll, 0, 0, 1);
    if (type == 0) {
        wheel(0, 0.36f, 0.75f, 0.36f, 0.12f, wr); wheel(0, 0.36f, -0.75f, 0.36f, 0.12f, wr);
        box(-0.04f, 0.45f, -0.7f, 0.04f, 0.55f, 0.7f, bc[0], bc[1], bc[2]);
        box(-0.04f, 0.36f, 0.65f, 0.04f, 0.95f, 0.72f, 0.2f, 0.2f, 0.22f);
        box(-0.35f, 0.95f, 0.6f, 0.35f, 1.0f, 0.68f, 0.15f, 0.15f, 0.15f);
        box(-0.1f, 0.6f, -0.5f, 0.1f, 0.66f, -0.2f, 0.15f, 0.15f, 0.15f);
        box(-0.18f, 0.6f, -0.25f, 0.18f, 1.05f, 0.2f, 0.15f, 0.20f, 0.45f);
        box(-0.22f, 1.05f, -0.3f, 0.22f, 1.75f, 0.15f, bc[0], bc[1], bc[2]);
        box(-0.30f, 1.2f, -0.1f, -0.22f, 1.55f, 0.55f, bc[0] * 0.8f, bc[1] * 0.8f, bc[2] * 0.8f);
        box(0.22f, 1.2f, -0.1f, 0.30f, 1.55f, 0.55f, bc[0] * 0.8f, bc[1] * 0.8f, bc[2] * 0.8f);
        sph(0, 1.95f, -0.05f, 0.17f, 6, 0.9f, 0.7f, 0.55f);
        sph(0, 2.02f, -0.07f, 0.2f, 6, bc[0] * 0.6f, bc[1] * 0.6f, bc[2] * 0.6f);
        if (nc >= 0) box(-0.3f, 0.9f, -1.0f, 0.3f, 1.55f, -0.35f, CG(0));
    } else if (type == 1) {
        wheel(0, 0.3f, 0.85f, 0.3f, 0.14f, wr); wheel(0, 0.3f, -0.8f, 0.3f, 0.14f, wr);
        box(-0.3f, 0.3f, -0.7f, 0.3f, 0.45f, 0.7f, bc[0], bc[1], bc[2]);
        box(-0.28f, 0.3f, -1.0f, 0.28f, 0.7f, -0.5f, bc[0], bc[1], bc[2]);
        box(-0.06f, 0.45f, 0.55f, 0.06f, 1.2f, 0.65f, bc[0] * 0.8f, bc[1] * 0.8f, bc[2] * 0.8f);
        box(-0.4f, 1.15f, 0.5f, 0.4f, 1.22f, 0.62f, 0.15f, 0.15f, 0.15f);
        box(-0.2f, 0.45f, -0.25f, 0.2f, 1.05f, 0.3f, 0.15f, 0.20f, 0.45f);
        box(-0.24f, 1.05f, -0.3f, 0.24f, 1.7f, 0.12f, 0.95f, 0.95f, 0.95f);
        sph(0, 1.88f, -0.08f, 0.17f, 6, 0.9f, 0.7f, 0.55f);
        sph(0, 1.95f, -0.1f, 0.2f, 6, 0.15f, 0.15f, 0.17f);
        if (nc >= 0) { box(-0.38f, 0.7f, -1.2f, 0.38f, 1.25f, -0.5f, CG(0)); box(-0.38f, 1.25f, -1.2f, 0.38f, 1.8f, -0.5f, CG(1)); }
    } else if (type == 2) {
        box(-0.95f, 0.4f, -2.1f, 0.95f, 1.0f, 2.1f, bc[0], bc[1], bc[2]);
        box(-0.82f, 1.0f, -1.0f, 0.82f, 1.55f, 0.9f, bc[0] * 0.9f, bc[1] * 0.9f, bc[2] * 0.9f);
        box(-0.84f, 1.1f, -0.9f, 0.84f, 1.45f, 0.8f, 0.12f, 0.18f, 0.28f);
        wheel(-0.95f, 0.4f, 1.3f, 0.4f, 0.28f, wr); wheel(0.95f, 0.4f, 1.3f, 0.4f, 0.28f, wr);
        wheel(-0.95f, 0.4f, -1.3f, 0.4f, 0.28f, wr); wheel(0.95f, 0.4f, -1.3f, 0.4f, 0.28f, wr);
        glDisable(GL_LIGHTING);
        box(-0.8f, 0.6f, 2.1f, -0.4f, 0.8f, 2.14f, 1.0f, 0.95f, 0.65f); box(0.4f, 0.6f, 2.1f, 0.8f, 0.8f, 2.14f, 1.0f, 0.95f, 0.65f);
        box(-0.8f, 0.6f, -2.14f, -0.4f, 0.8f, -2.1f, 0.9f, 0.1f, 0.1f); box(0.4f, 0.6f, -2.14f, 0.8f, 0.8f, -2.1f, 0.9f, 0.1f, 0.1f);
        glEnable(GL_LIGHTING);
        if (nc >= 0) for (i = 0; i < 3; i++) { float x0 = -0.77f + i * 0.52f; box(x0, 1.55f, -0.6f, x0 + 0.46f, 2.0f, 0.4f, CG(i)); }
    } else {
        box(-1.05f, 0.6f, -2.7f, 1.05f, 2.7f, 0.9f, bc[0], bc[1], bc[2]);
        box(-1.0f, 0.6f, 0.9f, 1.0f, 1.8f, 2.7f, bc[0] * 0.9f, bc[1] * 0.9f, bc[2] * 0.9f);
        box(-0.9f, 1.2f, 2.0f, 0.9f, 1.7f, 2.72f, 0.12f, 0.18f, 0.28f);
        wheel(-1.0f, 0.45f, 1.8f, 0.45f, 0.3f, wr); wheel(1.0f, 0.45f, 1.8f, 0.45f, 0.3f, wr);
        wheel(-1.0f, 0.45f, -1.7f, 0.45f, 0.3f, wr); wheel(1.0f, 0.45f, -1.7f, 0.45f, 0.3f, wr);
        glDisable(GL_LIGHTING);
        box(-0.85f, 0.8f, 2.7f, -0.45f, 1.0f, 2.74f, 1.0f, 0.95f, 0.65f); box(0.45f, 0.8f, 2.7f, 0.85f, 1.0f, 2.74f, 1.0f, 0.95f, 0.65f);
        box(-0.85f, 0.8f, -2.74f, -0.45f, 1.0f, -2.7f, 0.9f, 0.1f, 0.1f); box(0.45f, 0.8f, -2.74f, 0.85f, 1.0f, -2.7f, 0.9f, 0.1f, 0.1f);
        glEnable(GL_LIGHTING);
        if (nc >= 0) for (i = 0; i < 5; i++) { float z0 = -2.5f + i * 0.68f; box(-0.4f, 2.7f, z0, 0.4f, 3.15f, z0 + 0.58f, CG(i)); }
    }
    glPopMatrix();
#undef CG
    (void)dk;
}

/* ------------------------------------------------------------ camera */
static float eyeX, eyeY, eyeZ, cR[3], cU[3], cF[3], tanHalf = 0.6f, aspectG = 1.77f;
static void setCamera(float ex, float ey, float ez, float tx, float ty, float tz, float fov)
{
    float f[3], r[3], u[3], m[16], l, top, right, nr = 0.5f;
    f[0] = tx - ex; f[1] = ty - ey; f[2] = tz - ez; l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]); if (l < 1e-5f) l = 1;
    f[0] /= l; f[1] /= l; f[2] /= l;
    r[0] = -f[2]; r[1] = 0; r[2] = f[0]; l = sqrtf(r[0] * r[0] + r[2] * r[2]); if (l < 1e-4f) { r[0] = 1; r[2] = 0; l = 1; }
    r[0] /= l; r[2] /= l;
    u[0] = r[1] * f[2] - r[2] * f[1]; u[1] = r[2] * f[0] - r[0] * f[2]; u[2] = r[0] * f[1] - r[1] * f[0];
    memcpy(cR, r, sizeof r); memcpy(cU, u, sizeof u); memcpy(cF, f, sizeof f);
    eyeX = ex; eyeY = ey; eyeZ = ez;
    aspectG = (float)winW / (float)(winH > 0 ? winH : 1);
    tanHalf = tanf(fov * PI / 360.0f); top = nr * tanHalf; right = top * aspectG;
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glFrustum(-right, right, -top, top, nr, 600.0);
    glMatrixMode(GL_MODELVIEW);
    memset(m, 0, sizeof m);
    m[0] = r[0]; m[1] = u[0]; m[2] = -f[0]; m[4] = r[1]; m[5] = u[1]; m[6] = -f[1]; m[8] = r[2]; m[9] = u[2]; m[10] = -f[2]; m[15] = 1;
    glLoadMatrixf(m); glTranslatef(-ex, -ey, -ez);
}

static int projectPt(float x, float y, float z, float* sx, float* sy)
{
    float dx = x - eyeX, dy = y - eyeY, dz = z - eyeZ, ex = dx * cR[0] + dy * cR[1] + dz * cR[2];
    float ey = dx * cU[0] + dy * cU[1] + dz * cU[2], ez = dx * cF[0] + dy * cF[1] + dz * cF[2], nx, ny; int on;
    if (ez > 0.5f) { nx = ex / (ez * tanHalf * aspectG); ny = ey / (ez * tanHalf); on = fabsf(nx) < 0.92f && fabsf(ny) < 0.85f; }
    else { nx = ex >= 0 ? 2.0f : -2.0f; ny = -2.0f; on = 0; }
    nx = clampf(nx, -0.92f, 0.92f); ny = clampf(ny, -0.85f, 0.85f);
    *sx = (nx * 0.5f + 0.5f) * winW; *sy = (ny * 0.5f + 0.5f) * winH;
    return on;
}

/* ------------------------------------------------------------ lighting */
static float sky[3], amb[4], lcol[4], nightF, sunPh;
static void computeLighting(void)
{
    float tt = (state == ST_PLAY || state == ST_PAUSE || state == ST_SUMMARY) ? dayT : DAY_LEN * 0.3f;
    float h = 7.0f + 16.0f * clampf(tt / DAY_LEN, 0, 1);
    float ph = clampf(PI * (h - 6.0f) / 14.0f, 0, PI), d = sinf(ph), f = smooth(0, 0.45f, d), k; int i;
    static const float night[3] = { 0.03f, 0.04f, 0.10f }, dusk[3] = { 0.85f, 0.45f, 0.30f }, day[3] = { 0.55f, 0.78f, 0.95f };
    static const float sunLo[3] = { 1.0f, 0.55f, 0.30f }, sunHi[3] = { 1.0f, 0.96f, 0.88f }, moon[3] = { 0.30f, 0.36f, 0.60f };
    static const float ambN[3] = { 0.14f, 0.16f, 0.26f }, ambD[3] = { 0.42f, 0.44f, 0.50f };
    sunPh = ph; nightF = 1.0f - smooth(0, 0.25f, d);
    for (i = 0; i < 3; i++) { float s = lerpf(night[i], dusk[i], smooth(0, 0.12f, d)); sky[i] = lerpf(s, day[i], smooth(0.12f, 0.5f, d)); }
    k = 0.25f + 0.75f * smooth(0, 0.2f, d);
    for (i = 0; i < 3; i++) { lcol[i] = lerpf(lerpf(sunLo[i], sunHi[i], f) * k, moon[i] * 0.6f, nightF); amb[i] = lerpf(ambN[i], ambD[i], smooth(0, 0.4f, d)); }
    lcol[3] = amb[3] = 1;
}

static void setupLights(void)
{
    float lpos[4], zero[4] = { 0, 0, 0, 1 };
    glEnable(GL_LIGHTING); glEnable(GL_NORMALIZE); glEnable(GL_COLOR_MATERIAL); glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);
    glEnable(GL_LIGHT0);
    if (nightF > 0.6f) { lpos[0] = -0.3f; lpos[1] = 0.8f; lpos[2] = 0.4f; }
    else { lpos[0] = -cosf(sunPh) * 0.8f; lpos[1] = sinf(sunPh) + 0.25f; lpos[2] = 0.5f; }
    lpos[3] = 0;
    glLightfv(GL_LIGHT0, GL_POSITION, lpos); glLightfv(GL_LIGHT0, GL_AMBIENT, zero);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, lcol); glLightfv(GL_LIGHT0, GL_SPECULAR, zero);
}

/* ------------------------------------------------------------ world drawing */
static void beacon(float x, float z, float rad, float h, const float* c, float a, float pulse)
{
    int i, seg = 28; float pr = rad * (0.94f + 0.06f * pulse);
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i <= seg; i++) {
        float an = 2 * PI * i / seg, cx = cosf(an) * 1.0f, cz = sinf(an) * 1.0f;
        glColor4f(c[0], c[1], c[2], a); glVertex3f(x + cx, 0.05f, z + cz);
        glColor4f(c[0], c[1], c[2], 0); glVertex3f(x + cx, h, z + cz);
    }
    glEnd();
    glBegin(GL_TRIANGLE_FAN);
    glColor4f(c[0], c[1], c[2], a * 0.30f); glVertex3f(x, 0.08f, z);
    for (i = 0; i <= seg; i++) { float an = 2 * PI * i / seg; glVertex3f(x + cosf(an) * pr, 0.08f, z + sinf(an) * pr); }
    glEnd();
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i <= seg; i++) {
        float an = 2 * PI * i / seg, cs = cosf(an), sn = sinf(an);
        glColor4f(c[0], c[1], c[2], a); glVertex3f(x + cs * pr, 0.1f, z + sn * pr); glVertex3f(x + cs * (pr - 0.5f), 0.1f, z + sn * (pr - 0.5f));
    }
    glEnd();
}

static void disc(float x, float y, float z, float rad, float r, float g, float b, float a)
{
    int i;
    glBegin(GL_TRIANGLE_FAN);
    glColor4f(r, g, b, a); glVertex3f(x, y, z);
    glColor4f(r, g, b, 0);
    for (i = 0; i <= 20; i++) { float an = 2 * PI * i / 20; glVertex3f(x + cosf(an) * rad, y, z + sinf(an) * rad); }
    glEnd();
}

static void beam(float x, float z, float h, float L, float W, float a)
{
    float fx = sinf(h), fz = cosf(h), rx = fz, rz = -fx, x0 = x + fx * 2.0f, z0 = z + fz * 2.0f;
    glBegin(GL_TRIANGLES);
    glColor4f(1, 0.95f, 0.7f, a); glVertex3f(x0, 0.1f, z0);
    glColor4f(1, 0.95f, 0.7f, 0); glVertex3f(x0 + fx * L + rx * W, 0.1f, z0 + fz * L + rz * W); glVertex3f(x0 + fx * L - rx * W, 0.1f, z0 + fz * L - rz * W);
    glEnd();
}

static void drawPed(const Ped* p, int id)
{
    float x, z, ang, sw = 0, pale[3] = { 0.9f, 0.72f, 0.58f };
    const float* c = palette[p->col];
    pedPos(p, &x, &z);
    ang = atan2f(p->x1 - p->x0, p->z1 - p->z0) * 180.0f / PI; if (p->dir < 0) ang += 180.0f;
    if (p->wait <= 0 && p->down <= 0) sw = sinf(gtime * 7 + id) * 28.0f;
    glPushMatrix(); glTranslatef(x, 0, z); glRotatef(ang, 0, 1, 0);
    if (p->down > 0) { glRotatef(90, 1, 0, 0); glTranslatef(0, 0, -0.3f); }
    glPushMatrix(); glTranslatef(0, 0.85f, 0); glRotatef(sw, 1, 0, 0); box(-0.22f, -0.85f, -0.1f, -0.02f, 0, 0.1f, 0.2f, 0.2f, 0.4f); glPopMatrix();
    glPushMatrix(); glTranslatef(0, 0.85f, 0); glRotatef(-sw, 1, 0, 0); box(0.02f, -0.85f, -0.1f, 0.22f, 0, 0.1f, 0.2f, 0.2f, 0.4f); glPopMatrix();
    box(-0.26f, 0.85f, -0.14f, 0.26f, 1.45f, 0.14f, c[0], c[1], c[2]);
    glPushMatrix(); glTranslatef(0, 1.4f, 0); glRotatef(-sw, 1, 0, 0); box(-0.36f, -0.6f, -0.07f, -0.26f, 0, 0.07f, c[0] * 0.8f, c[1] * 0.8f, c[2] * 0.8f); glPopMatrix();
    glPushMatrix(); glTranslatef(0, 1.4f, 0); glRotatef(sw, 1, 0, 0); box(0.26f, -0.6f, -0.07f, 0.36f, 0, 0.07f, c[0] * 0.8f, c[1] * 0.8f, c[2] * 0.8f); glPopMatrix();
    sph(0, 1.62f, 0, 0.17f, 6, pale[0], pale[1], pale[2]);
    glPopMatrix();
}

static void drawSite(const Site* s)
{
    int i; float blink = (sinf(gtime * 6) > 0) ? 1.0f : 0.25f;
    glPushMatrix(); glTranslatef(s->cx, 0, s->cz); if (!s->horiz) glRotatef(90, 0, 1, 0);
    for (i = 0; i < 8; i++) {
        float z0 = -6.0f + i * 1.5f; int w = i & 1;
        box(-0.45f, 0.55f, z0, 0.45f, 1.15f, z0 + 1.5f, w ? 0.95f : 0.85f, w ? 0.95f : 0.15f, w ? 0.95f : 0.1f);
        box(-0.35f, 0, z0 + 0.1f, -0.2f, 0.55f, z0 + 0.25f, 0.3f, 0.3f, 0.3f);
        box(0.2f, 0, z0 + 1.25f, 0.35f, 0.55f, z0 + 1.4f, 0.3f, 0.3f, 0.3f);
    }
    box(-2.1f, 0, -2.5f, -1.9f, 1.6f, -2.3f, 0.35f, 0.35f, 0.35f); box(-2.1f, 0, 2.3f, -1.9f, 1.6f, 2.5f, 0.35f, 0.35f, 0.35f);
    box(-2.15f, 1.6f, -2.6f, -1.95f, 3.1f, 2.6f, 0.85f, 0.1f, 0.1f);
    box(-2.18f, 2.1f, -2.2f, -1.92f, 2.6f, 2.2f, 0.95f, 0.95f, 0.95f);
    for (i = 0; i < 4; i++) {
        float zz = (i < 2 ? -1.0f : 1.0f) * (i & 1 ? 5.0f : 1.8f);
        cone(-1.3f, 0, zz, 0.35f, 0.9f, 8, 1.0f, 0.5f, 0.1f); cone(1.3f, 0, zz, 0.35f, 0.9f, 8, 1.0f, 0.5f, 0.1f);
    }
    /* excavator */
    box(2.5f, 0, -4.5f, 5.5f, 0.6f, -1.5f, 0.15f, 0.15f, 0.15f);
    box(2.8f, 0.6f, -4.2f, 5.0f, 2.2f, -1.8f, 0.95f, 0.75f, 0.1f);
    box(1.0f, 1.4f, -3.2f, 2.9f, 1.8f, -2.6f, 0.95f, 0.75f, 0.1f);
    glDisable(GL_LIGHTING);
    box(-0.15f, 1.15f, -5.9f, 0.15f, 1.5f, -5.6f, 1.0f * blink, 0.6f * blink, 0.1f * blink);
    box(-0.15f, 1.15f, 5.6f, 0.15f, 1.5f, 5.9f, 1.0f * (1.25f - blink), 0.6f * (1.25f - blink), 0.1f);
    glEnable(GL_LIGHTING);
    glPopMatrix();
}

static void nearestTarget(float* tx, float* tz, const float** col, int* found)
{
    int i; float best = 1e9f; static const float orange[3] = { 1.0f, 0.65f, 0.15f };
    *found = 0;
    for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1) {
        float dx = houses[orders[i].house].mx - px, dz = houses[orders[i].house].mz - pz, d = dx * dx + dz * dz;
        if (d < best) { best = d; *tx = houses[orders[i].house].mx; *tz = houses[orders[i].house].mz; *col = palette[orders[i].colorIdx < 0 ? 0 : orders[i].colorIdx]; *found = 1; }
    }
    if (*found) return;
    for (i = 0; i < nRests; i++) if (countWaitingAt(i) > 0) {
        float dx = rests[i].mx - px, dz = rests[i].mz - pz, d = dx * dx + dz * dz;
        if (d < best) { best = d; *tx = rests[i].mx; *tz = rests[i].mz; *col = orange; *found = 1; }
    }
}

static void playerCargo(float cc[5][3], int* nc)
{
    int i; *nc = 0;
    for (i = 0; i < MAXORD && *nc < 5; i++) if (orders[i].active && orders[i].state == 1) {
        const float* p = palette[orders[i].colorIdx < 0 ? 0 : orders[i].colorIdx];
        cc[*nc][0] = p[0]; cc[*nc][1] = p[1]; cc[*nc][2] = p[2]; (*nc)++;
    }
}

static void drawWorld(int showPlayer, int gameplay)
{
    int i; float cc[5][3]; int nc;
    glCallList(listGround); glCallList(listBuild); glCallList(listWin);
    if (nightF > 0.5f) { glDisable(GL_LIGHTING); glCallList(listWinNight); glEnable(GL_LIGHTING); }
    for (i = 0; i < nSites; i++) drawSite(&sites[i]);
    for (i = 0; i < nLamps; i++) {
        glDisable(GL_LIGHTING);
        box(lamps[i][0] - 0.25f, 6.0f, lamps[i][1] - 0.25f, lamps[i][0] + 0.25f, 6.5f, lamps[i][1] + 0.25f,
            lerpf(0.55f, 1.0f, nightF), lerpf(0.55f, 0.9f, nightF), lerpf(0.55f, 0.55f, nightF));
        glEnable(GL_LIGHTING);
    }
    for (i = 0; i < NCAR; i++) drawVehModel(cars[i].type, carCols[cars[i].col], cars[i].x, cars[i].z, cars[i].h, 0, cars[i].wheel, NULL, -1);
    for (i = 0; i < NPED; i++) drawPed(&peds[i], i);
    if (showPlayer) {
        float roll = -steerVis * clampf(fabsf(vel) / 10.0f, 0, 1) * (curVeh >= 2 ? 2.5f : 10.0f);
        playerCargo(cc, &nc);
        drawVehModel(curVeh, vt[curVeh].col, px, pz, heading, roll, wheelRot, (const float(*)[3])cc, nc);
    }

    /* transparent / unlit pass */
    glDisable(GL_LIGHTING); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glDepthMask(GL_FALSE);
    for (i = 0; i < NCAR; i++) { glBegin(GL_TRIANGLE_FAN); glColor4f(0, 0, 0, 0.3f); glVertex3f(cars[i].x, 0.06f, cars[i].z);
        { int k; for (k = 0; k <= 12; k++) { float a = 2 * PI * k / 12; glColor4f(0, 0, 0, 0); glVertex3f(cars[i].x + cosf(a) * 2.3f, 0.06f, cars[i].z + sinf(a) * 2.3f); } } glEnd(); }
    if (showPlayer) { int k; glBegin(GL_TRIANGLE_FAN); glColor4f(0, 0, 0, 0.35f); glVertex3f(px, 0.06f, pz);
        for (k = 0; k <= 14; k++) { float a = 2 * PI * k / 14; glColor4f(0, 0, 0, 0); glVertex3f(px + cosf(a) * ef.rad * 1.6f, 0.06f, pz + sinf(a) * ef.rad * 1.6f); } glEnd(); }
    if (nightF > 0.05f) {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        for (i = 0; i < nLamps; i++) disc(lamps[i][0], 0.1f, lamps[i][1], 9.0f, 1.0f, 0.8f, 0.4f, 0.4f * nightF);
        for (i = 0; i < NCAR; i++) beam(cars[i].x, cars[i].z, cars[i].h, 11.0f, 4.0f, 0.3f * nightF);
        if (showPlayer) beam(px, pz, heading, 18.0f, 6.0f, 0.4f * nightF);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    if (gameplay) {
        float pulse = 0.5f + 0.5f * sinf(gtime * 4), tx = 0, tz = 0; const float* col = NULL; int found;
        static const float orange[3] = { 1.0f, 0.65f, 0.15f }, dimc[3] = { 0.8f, 0.8f, 0.8f };
        for (i = 0; i < nRests; i++) {
            if (countWaitingAt(i) > 0) beacon(rests[i].mx, rests[i].mz, MARK_R, 55.0f, orange, 0.75f, pulse);
            else beacon(rests[i].mx, rests[i].mz, MARK_R * 0.4f, 6.0f, dimc, 0.25f, 0);
        }
        for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1)
            beacon(houses[orders[i].house].mx, houses[orders[i].house].mz, MARK_R, 60.0f, palette[orders[i].colorIdx < 0 ? 0 : orders[i].colorIdx], 0.8f, pulse);
        nearestTarget(&tx, &tz, &col, &found);
        if (found) {
            float dx = tx - px, dz = tz - pz;
            if (dx * dx + dz * dz > MARK_R * MARK_R) {
                glPushMatrix(); glTranslatef(px, curVeh >= 3 ? 4.4f : 3.6f, pz); glRotatef(atan2f(dx, dz) * 180.0f / PI, 0, 1, 0);
                glColor4f(col[0], col[1], col[2], 0.95f);
                glBegin(GL_TRIANGLES); glVertex3f(0, 0, 2.6f); glVertex3f(-0.9f, 0, 1.2f); glVertex3f(0.9f, 0, 1.2f); glEnd();
                glBegin(GL_QUADS); glVertex3f(-0.25f, 0, 1.3f); glVertex3f(0.25f, 0, 1.3f); glVertex3f(0.25f, 0, 0.2f); glVertex3f(-0.25f, 0, 0.2f); glEnd();
                glPopMatrix();
            }
        }
    }
    glDepthMask(GL_TRUE); glDisable(GL_BLEND);
}

static void renderScene(void)
{
    float fogc[4], fx, fz;
    glViewport(0, 0, winW, winH);
    if (state == ST_GARAGE) glClearColor(0.10f, 0.11f, 0.15f, 1); else glClearColor(sky[0], sky[1], sky[2], 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); glDepthMask(GL_TRUE); glDisable(GL_BLEND);

    if (state == ST_GARAGE) {
        static const float dist[NV] = { 4.2f, 4.6f, 7.5f, 9.0f };
        float d = dist[gSel], ang = 0.7f, ex = sinf(ang) * d, ez = cosf(ang) * d, rx = -(-ex), tx, tz, l;
        float fw[2];
        fw[0] = -ex; fw[1] = -ez; l = sqrtf(fw[0] * fw[0] + fw[1] * fw[1]); fw[0] /= l; fw[1] /= l;
        rx = -fw[1]; tx = rx * d * 0.30f; tz = fw[0] * d * 0.30f;
        setCamera(ex, 2.0f + d * 0.12f, ez, tx, 0.9f, tz, 50.0f);
        glDisable(GL_FOG); setupLights();
        cyl(0, -0.1f, 0, d * 1.1f, 0.1f, 40, 0.20f, 0.21f, 0.25f);
        cyl(0, -0.08f, 0, d * 1.1f + 0.1f, 0.08f, 40, 0.9f, 0.7f, 0.2f);
        cyl(0, -0.02f, 0, d * 1.04f, 0.1f, 40, 0.20f, 0.21f, 0.25f);
        drawVehModel(gSel, vt[gSel].col, 0, 0, gtime * 0.5f, 0, gtime * 120.0f, NULL, 0);
        return;
    }
    if (state == ST_PLAY || state == ST_PAUSE || state == ST_SUMMARY) {
        float fov = 62.0f + 10.0f * clampf(fabsf(vel) / (ef.maxv > 1 ? ef.maxv : 1), 0, 1), h = 2.5f + camDistCur * 0.32f;
        float sh = camShake * 0.35f;
        fx = sinf(camYaw); fz = cosf(camYaw);
        setCamera(px - fx * camDistCur + sinf(gtime * 55) * sh, h + cosf(gtime * 47) * sh, pz - fz * camDistCur,
                  px + fx * 3.0f, 1.4f, pz + fz * 3.0f, fov);
    } else {
        float a = gtime * 0.08f;
        setCamera(90 + sinf(a) * 150, 70, 90 + cosf(a) * 150, 90, 6, 90, 55);
    }
    fogc[0] = sky[0]; fogc[1] = sky[1]; fogc[2] = sky[2]; fogc[3] = 1;
    glEnable(GL_FOG); glFogi(GL_FOG_MODE, GL_LINEAR); glFogfv(GL_FOG_COLOR, fogc); glFogf(GL_FOG_START, 90.0f); glFogf(GL_FOG_END, 380.0f);
    setupLights();
    drawWorld(state == ST_PLAY || state == ST_PAUSE || state == ST_SUMMARY, state == ST_PLAY || state == ST_PAUSE);
    glDisable(GL_FOG);
}

/* ------------------------------------------------------------ 2D UI */
static void begin2D(void)
{
    glViewport(0, 0, winW, winH);
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0, winW, 0, winH, -1, 1);
    glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    glDisable(GL_DEPTH_TEST); glDisable(GL_LIGHTING); glDisable(GL_FOG);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}
static void rect(float x, float y, float w, float h, float r, float g, float b, float a)
{
    glColor4f(r, g, b, a);
    glBegin(GL_QUADS); glVertex2f(x, y); glVertex2f(x + w, y); glVertex2f(x + w, y + h); glVertex2f(x, y + h); glEnd();
}
static void txt(int f, float x, float y, const char* s) { glRasterPos2f(x, y); glListBase(fontBase[f] - 32); glCallLists((GLsizei)strlen(s), GL_UNSIGNED_BYTE, s); }
static void txtc(int f, float x, float y, const char* s, float r, float g, float b) { glColor3f(0, 0, 0); txt(f, x + 1, y - 1, s); glColor3f(r, g, b); txt(f, x, y, s); }
static void txtmid(int f, float cx, float y, const char* s, float r, float g, float b) { txtc(f, cx - (float)strlen(s) * fontW[f] * 0.5f, y, s, r, g, b); }
static void bar(float x, float y, float w, float h, float frac, float r, float g, float b)
{
    rect(x, y, w, h, 0, 0, 0, 0.55f); rect(x + 1, y + 1, (w - 2) * clampf(frac, 0, 1), h - 2, r, g, b, 1);
}
static void tempColor(float t, float* r, float* g, float* b) { t = clampf(t / 100.0f, 0, 1); *r = lerpf(0.4f, 1.0f, t); *g = lerpf(0.6f, 0.45f, t); *b = lerpf(1.0f, 0.1f, t); }

static int button(int id, float x, float y, float w, float h, const char* label, int font, int enabled)
{
    int hover = mouseX >= x && mouseX <= x + w && mouseY >= y && mouseY <= y + h, sel, click = 0;
    if (hover && mouseMoved) uiSel = id;
    sel = (uiSel == id);
    if (sel) rect(x - 3, y - 3, w + 6, h + 6, 1.0f, 0.8f, 0.3f, 0.9f);
    rect(x, y, w, h, sel ? 0.20f : 0.10f, sel ? 0.24f : 0.12f, sel ? 0.34f : 0.18f, 0.93f);
    if (label[0]) {
        float tr = enabled ? 1.0f : 0.5f;
        txtmid(font, x + w / 2, y + h / 2 - (font == 0 ? 5.0f : 8.0f), label, tr, tr, enabled ? (sel ? 0.6f : 1.0f) : 0.5f);
    }
    if (enabled || 1) {
        if (hover && mouseClick) { click = 1; uiSel = id; }
        if (sel && pressed[VK_RETURN]) click = 1;
    }
    if (click) { mouseClick = 0; pressed[VK_RETURN] = 0; }
    if (id + 1 > uiCount) uiCount = id + 1;
    return click;
}

static void drawMinimap(void)
{
    float S = 200, x0 = winW - S - 14, y0 = winH - S - 14, cx = x0 + S / 2, cy = y0 + S / 2, sc = 8.0f;
    float fx = sinf(heading), fz = cosf(heading), m[16] = { 0 }, pxt = px / TS, pzt = pz / TS;
    int i;
    #define MMX(xw, zw) (cx + (((xw) / TS - pxt) * (-fz) + ((zw) / TS - pzt) * fx) * sc)
    #define MMY(xw, zw) (cy + (((xw) / TS - pxt) * fx + ((zw) / TS - pzt) * fz) * sc)
    rect(x0 - 4, y0 - 4, S + 8, S + 8, 0, 0, 0, 0.5f);
    glEnable(GL_SCISSOR_TEST); glScissor((int)x0, (int)y0, (int)S, (int)S);
    m[0] = -fz; m[1] = fx; m[4] = fx; m[5] = fz; m[10] = 1; m[15] = 1;
    glPushMatrix(); glTranslatef(cx, cy, 0); glScalef(sc, sc, 1); glMultMatrixf(m); glTranslatef(-pxt, -pzt, 0);
    glCallList(listMini); glPopMatrix();
    /* one-way arrows + closures */
    for (i = 0; i < 5; i++) {
        int s;
        for (s = 0; s < 4; s++) {
            float mid = (7 * s + 4.5f) * TS, lane;
            for (lane = 3.0f; lane < 10.0f; lane += 6.0f) {
                if (oneWayH[i]) { float ax = MMX(mid, i * BANDW + lane), ay = MMY(mid, i * BANDW + lane), dvx = oneWayH[i] * (-fz), dvy = oneWayH[i] * fx;
                    glColor4f(0.8f, 0.9f, 1, 0.9f); glBegin(GL_TRIANGLES); glVertex2f(ax + dvx * 5, ay + dvy * 5); glVertex2f(ax - dvx * 3 - dvy * 3, ay - dvy * 3 + dvx * 3); glVertex2f(ax - dvx * 3 + dvy * 3, ay - dvy * 3 - dvx * 3); glEnd(); }
                if (oneWayV[i]) { float ax = MMX(i * BANDW + lane, mid), ay = MMY(i * BANDW + lane, mid), dvx = oneWayV[i] * fx, dvy = oneWayV[i] * fz;
                    glColor4f(0.8f, 0.9f, 1, 0.9f); glBegin(GL_TRIANGLES); glVertex2f(ax + dvx * 5, ay + dvy * 5); glVertex2f(ax - dvx * 3 - dvy * 3, ay - dvy * 3 + dvx * 3); glVertex2f(ax - dvx * 3 + dvy * 3, ay - dvy * 3 - dvx * 3); glEnd(); }
            }
        }
    }
    for (i = 0; i < nSites; i++) { float ax = MMX(sites[i].cx, sites[i].cz), ay = MMY(sites[i].cx, sites[i].cz); rect(ax - 4, ay - 4, 8, 8, 1.0f, 0.15f, 0.1f, 1); rect(ax - 3, ay - 1, 6, 2, 1, 1, 1, 1); }
    for (i = 0; i < NCAR; i++) { float ax = MMX(cars[i].x, cars[i].z), ay = MMY(cars[i].x, cars[i].z); rect(ax - 1.5f, ay - 1.5f, 3, 3, 0.9f, 0.9f, 0.3f, 0.9f); }
    glDisable(GL_SCISSOR_TEST);
    for (i = 0; i < nRests; i++) {
        float mx = clampf(MMX(rests[i].mx, rests[i].mz), x0 + 8, x0 + S - 8), my = clampf(MMY(rests[i].mx, rests[i].mz), y0 + 8, y0 + S - 8);
        int w = countWaitingAt(i); char b[4]; float sz = w > 0 ? 6.0f + 2.0f * sinf(gtime * 6) : 4.0f;
        rect(mx - sz, my - sz, sz * 2, sz * 2, 1.0f, w > 0 ? 0.65f : 0.35f, 0.1f, 1);
        b[0] = (char)('A' + i); b[1] = 0; txtc(0, mx + 8, my - 5, b, 1, 0.9f, 0.6f);
    }
    for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1) {
        const float* p = palette[orders[i].colorIdx < 0 ? 0 : orders[i].colorIdx];
        float mx = clampf(MMX(houses[orders[i].house].mx, houses[orders[i].house].mz), x0 + 6, x0 + S - 6), my = clampf(MMY(houses[orders[i].house].mx, houses[orders[i].house].mz), y0 + 6, y0 + S - 6);
        rect(mx - 6, my - 6, 12, 12, 1, 1, 1, 1); rect(mx - 4.5f, my - 4.5f, 9, 9, p[0], p[1], p[2], 1);
    }
    glColor4f(1, 1, 1, 1);
    glBegin(GL_TRIANGLES); glVertex2f(cx, cy + 10); glVertex2f(cx - 6, cy - 6); glVertex2f(cx + 6, cy - 6); glEnd();
    #undef MMX
    #undef MMY
}

static void drawMarker(float x, float z, const char* label, const float* c)
{
    float sx, sy, dx = x - px, dz = z - pz; char b[64]; int on = projectPt(x, 24.0f, z, &sx, &sy);
    sprintf(b, "%s %dm", label, (int)sqrtf(dx * dx + dz * dz));
    if (on) txtmid(0, sx, sy, b, c[0], c[1], c[2]);
    else { rect(sx - 6, sy - 6, 12, 12, 1, 1, 1, 0.9f); rect(sx - 4, sy - 4, 8, 8, c[0], c[1], c[2], 1); txtmid(0, sx, sy + 10, b, c[0], c[1], c[2]); }
}

static void drawHUD(void)
{
    char b[128]; int i, row = 0, nc;
    float hrs = 7.0f + 16.0f * clampf(dayT / DAY_LEN, 0, 1); int hh = (int)hrs, mm = (int)((hrs - hh) * 60);
    static const float orange[3] = { 1.0f, 0.75f, 0.3f };

    rect(10, winH - 112, 270, 102, 0, 0, 0, 0.45f);
    sprintf(b, "DAY %d    %02d:%02d", sv.days + 1, hh, mm); txtc(1, 22, winH - 40, b, 1, 1, 1);
    sprintf(b, "$%d", sv.money); txtc(1, 22, winH - 72, b, 0.5f, 1, 0.5f);
    sprintf(b, "%s  cap %d", vt[curVeh].name, ef.cap); txtc(0, 130, winH - 72, b, 0.9f, 0.9f, 0.9f);
    bar(22, winH - 104, 246, 10, dayT / DAY_LEN, 1.0f, 0.75f, 0.2f);

    drawMinimap();

    nc = countCarried();
    rect(10, 10, 320, 46 + nc * 34, 0, 0, 0, 0.45f);
    sprintf(b, "Carrying %d/%d   (heat | condition)", nc, ef.cap); txtc(0, 22, 20 + nc * 34 + 16, b, 1, 1, 1);
    for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1) {
        Order* o = &orders[i]; const float* p = palette[o->colorIdx < 0 ? 0 : o->colorIdx];
        float r, g, bl, y = 18 + row * 34; int tip = (int)(o->base * 0.7f * (o->temp / 100.0f) * (o->intact / 100.0f) + 0.5f);
        rect(22, y, 22, 26, p[0], p[1], p[2], 1);
        tempColor(o->temp, &r, &g, &bl);
        bar(52, y + 14, 130, 12, o->temp / 100.0f, r, g, bl);
        bar(52, y, 130, 10, o->intact / 100.0f, 0.5f, 0.9f, 0.4f);
        sprintf(b, "%3d%%  ~$%d", (int)(o->temp + 0.5f), (int)(o->base + 0.5f) + tip); txtc(0, 194, y + 8, b, 1, 1, 1);
        row++;
    }

    for (i = 0; i < nRests; i++) { int w = countWaitingAt(i); if (w > 0) { sprintf(b, "%c x%d", 'A' + i, w); drawMarker(rests[i].mx, rests[i].mz, b, orange); } }
    for (i = 0; i < MAXORD; i++) if (orders[i].active && orders[i].state == 1)
        drawMarker(houses[orders[i].house].mx, houses[orders[i].house].mz, "DELIVER", palette[orders[i].colorIdx < 0 ? 0 : orders[i].colorIdx]);

    if (hintSlow) txtmid(1, winW / 2.0f, 130, "SLOW DOWN!", 1, 0.85f, 0.3f);
    if (hintFull) txtmid(1, winW / 2.0f, 130, "Vehicle full - deliver first", 1, 0.5f, 0.4f);
    if (wrongWay && ((int)(gtime * 4) & 1)) txtmid(2, winW / 2.0f, winH / 2.0f + 120, "WRONG WAY", 1, 0.2f, 0.1f);
    for (i = 0; i < nToasts; i++) {
        float a = clampf(toasts[i].t / 0.6f, 0, 1);
        txtmid(0, winW / 2.0f, winH - 40 - i * 24.0f, toasts[i].s, toasts[i].r * a, toasts[i].g * a, toasts[i].b * a);
    }
    sprintf(b, "%d km/h", (int)(fabsf(vel) * 3.6f)); txtc(1, winW - 170, 18, b, 1, 1, 1);
    txtc(0, winW - 520, 56, "WASD/Arrows drive  Space brake  C camera  P pause", 0.85f, 0.85f, 0.85f);
    if (camShake > 0.15f) rect(0, 0, (float)winW, (float)winH, 0.8f, 0.0f, 0.0f, camShake * 0.25f);
}

static void drawVehStats(float x, float y, int v)
{
    Eff e = effStats(v);
    bar(x, y + 60, 130, 11, e.maxv / 27.0f, 1.0f, 0.6f, 0.2f);
    bar(x, y + 42, 130, 11, e.accel / 15.0f, 0.9f, 0.9f, 0.3f);
    bar(x, y + 24, 130, 11, e.turn / 3.0f, 0.4f, 0.8f, 1.0f);
    bar(x, y + 6, 130, 11, e.cap / 5.0f, 0.5f, 0.9f, 0.4f);
    bar(x, y - 12, 130, 11, (2.6f - e.cool) / 2.0f, 0.9f, 0.5f, 0.9f);
}

static void screenMenu(void)
{
    float cx = winW / 2.0f, cy = winH / 2.0f; char b[96];
    rect(0, 0, (float)winW, (float)winH, 0, 0, 0, 0.30f);
    txtmid(2, cx, cy + 190, "RUSH ORDER", 1.0f, 0.85f, 0.3f);
    txtmid(1, cx, cy + 140, "3D food delivery through a living city", 1, 1, 1);
    if (button(0, cx - 160, cy + 20, 320, 56, "START", 1, 1)) { gSel = clampi(sv.lastVeh, 0, NV - 1); if (!sv.owned[gSel]) gSel = 0; uiMsg[0] = 0; goState(ST_GARAGE); }
    if (button(1, cx - 160, cy - 54, 320, 56, "CONTROLS", 1, 1)) goState(ST_CONTROLS);
    if (button(2, cx - 160, cy - 128, 320, 56, "EXIT", 1, 1)) running = 0;
    if (button(3, winW - 150.0f, 16, 134, 28, "Reset data", 0, 1)) { goState(ST_RESET); uiSel = 1; }
    sprintf(b, "Wallet $%d   Days played %d   Deliveries %d   Best day $%d", sv.money, sv.days, sv.totalDeliv, sv.bestDay);
    txtc(0, 18, 24, b, 0.9f, 0.9f, 0.9f);
}

static void screenControls(void)
{
    float cx = winW / 2.0f, y = winH * 0.5f + 190;
    static const char* l[] = {
        "W / Up            accelerate",   "S / Down          brake, then reverse", "A D / Left Right  steer",
        "Space             handbrake",    "C or mouse wheel  camera distance",    "P or Esc          pause",
        "F11               fullscreen",   "Menus             mouse, or Up/Down + Enter (Left/Right in garage)",
        "",
        "Pick up orders at orange beacons, deliver to coloured ones. Slow down inside the ring.",
        "Food cools while carried - fast, careful driving earns bigger tips.",
        "Watch out: traffic, pedestrians, one-way streets (blue on the minimap) and road works." };
    int i;
    rect(0, 0, (float)winW, (float)winH, 0, 0, 0, 0.55f);
    txtmid(1, cx, y + 40, "CONTROLS", 1.0f, 0.85f, 0.3f);
    for (i = 0; i < (int)(sizeof l / sizeof l[0]); i++) txtmid(0, cx, y - i * 26.0f, l[i], 0.92f, 0.92f, 0.92f);
    if (button(0, cx - 100, 50, 200, 50, "BACK", 1, 1)) goState(ST_MENU);
}

static void screenReset(void)
{
    float cx = winW / 2.0f, cy = winH / 2.0f;
    rect(0, 0, (float)winW, (float)winH, 0, 0, 0, 0.6f);
    rect(cx - 330, cy - 110, 660, 220, 0.08f, 0.09f, 0.13f, 0.97f);
    txtmid(1, cx, cy + 60, "Erase ALL progress?", 1, 0.5f, 0.4f);
    txtmid(0, cx, cy + 20, "Money, unlocked vehicles, upgrades and stats will be deleted.", 0.9f, 0.9f, 0.9f);
    if (button(0, cx - 250, cy - 80, 220, 52, "Yes, erase", 1, 1)) { freshSave(); saveGame(); gSel = 0; setMsg("Data reset."); goState(ST_MENU); }
    if (button(1, cx + 30, cy - 80, 220, 52, "Cancel", 1, 1)) goState(ST_MENU);
}

static void screenGarage(void)
{
    char b[128]; int i, u; float W = (float)winW, H = (float)winH, px0 = W - 420;
    Eff e = effStats(gSel); int owned = sv.owned[gSel];
    rect(0, H - 130, W, 130, 0, 0, 0, 0.55f);
    txtc(1, 20, H - 40, "GARAGE", 1, 0.85f, 0.3f);
    sprintf(b, "$%d", sv.money); txtc(1, W - 170, H - 40, b, 0.5f, 1, 0.5f);
    for (i = 0; i < NV; i++) {
        float x = 20 + i * 190;
        if (button(i, x, H - 118, 180, 44, vt[i].name, 1, 1)) gSel = i;
        if (i == gSel) rect(x, H - 122, 180, 4, 1, 0.8f, 0.3f, 1);
        if (!sv.owned[i]) txtc(0, x + 12, H - 108, "LOCKED", 1, 0.5f, 0.4f);
        else if (i == curVeh && sv.lastVeh == i) txtc(0, x + 12, H - 108, "last used", 0.6f, 1, 0.6f);
    }
    rect(10, 100, 330, 290, 0, 0, 0, 0.5f);
    txtc(1, 22, 350, vt[gSel].name, 1, 1, 1);
    txtc(0, 22, 322, vt[gSel].blurb, 0.85f, 0.85f, 0.85f);
    txtc(0, 22, 168 + 60, "Speed", 1.0f, 0.6f, 0.2f); txtc(0, 22, 168 + 42, "Accel", 0.9f, 0.9f, 0.3f);
    txtc(0, 22, 168 + 24, "Handling", 0.4f, 0.8f, 1.0f); txtc(0, 22, 168 + 6, "Capacity", 0.5f, 0.9f, 0.4f);
    txtc(0, 22, 168 - 12, "Insulation", 0.9f, 0.5f, 0.9f);
    drawVehStats(160, 168, gSel);
    (void)e;
    for (u = 0; u < NU; u++) {
        float y = H - 230 - u * 74; int lvl = sv.upg[gSel][u], cost = lvl < 3 ? upCost(gSel, u, lvl) : 0, k;
        if (button(NV + u, px0, y, 400, 64, "", 0, owned)) {
            if (!owned) setMsg("Unlock the %s first.", vt[gSel].name);
            else if (lvl >= 3) setMsg("%s is already maxed.", upName[u]);
            else if (sv.money < cost) setMsg("Not enough money ($%d needed).", cost);
            else { sv.money -= cost; sv.upg[gSel][u]++; saveGame(); setMsg("%s upgraded to level %d!", upName[u], lvl + 1); }
        }
        txtc(1, px0 + 14, y + 34, upName[u], owned ? 1.0f : 0.5f, owned ? 1.0f : 0.5f, owned ? 1.0f : 0.5f);
        txtc(0, px0 + 14, y + 10, upDesc[u], 0.75f, 0.75f, 0.75f);
        for (k = 0; k < 3; k++) rect(px0 + 230 + k * 24, y + 38, 20, 14, k < lvl ? 1.0f : 0.25f, k < lvl ? 0.8f : 0.25f, k < lvl ? 0.2f : 0.3f, 1);
        if (lvl >= 3) txtc(0, px0 + 300, y + 10, "MAX", 0.5f, 1, 0.5f);
        else { sprintf(b, "$%d", cost); txtc(0, px0 + 300, y + 10, b, sv.money >= cost ? 0.5f : 1.0f, sv.money >= cost ? 1.0f : 0.4f, 0.4f); }
    }
    if (owned) {
        if (button(NV + NU, 20, 24, 300, 60, "DRIVE!", 1, 1)) { sv.lastVeh = gSel; startDay(); return; }
    } else {
        sprintf(b, "UNLOCK  $%d", vt[gSel].price);
        if (button(NV + NU, 20, 24, 300, 60, b, 1, 1)) {
            if (sv.money >= vt[gSel].price) { sv.money -= vt[gSel].price; sv.owned[gSel] = 1; saveGame(); setMsg("%s unlocked!", vt[gSel].name); }
            else setMsg("Need $%d more to unlock the %s.", vt[gSel].price - sv.money, vt[gSel].name);
        }
    }
    if (button(NV + NU + 1, 340, 24, 160, 60, "BACK", 1, 1)) goState(ST_MENU);
    if (uiMsg[0]) txtmid(0, W / 2.0f, 100, uiMsg, 1, 0.9f, 0.5f);
    txtc(0, W - 400, 24, "Left/Right: switch vehicle   Enter/click: buy", 0.8f, 0.8f, 0.8f);
}

static void screenPause(void)
{
    float cx = winW / 2.0f, cy = winH / 2.0f;
    rect(0, 0, (float)winW, (float)winH, 0, 0, 0, 0.5f);
    txtmid(2, cx, cy + 90, "PAUSED", 1, 1, 1);
    if (button(0, cx - 160, cy - 10, 320, 56, "RESUME", 1, 1)) goState(ST_PLAY);
    if (button(1, cx - 160, cy - 84, 320, 56, "QUIT TO MENU", 1, 1)) { playerActive = 0; memset(orders, 0, sizeof orders); saveGame(); goState(ST_MENU); }
}

static void screenSummary(void)
{
    char b[160]; float cx = winW / 2.0f, y0 = winH / 2.0f - 200;
    rect(0, 0, (float)winW, (float)winH, 0, 0, 0, 0.55f);
    rect(cx - 330, y0, 660, 440, 0.08f, 0.09f, 0.13f, 0.96f);
    sprintf(b, "DAY %d COMPLETE", sv.days); txtmid(1, cx, y0 + 395, b, 1, 0.85f, 0.3f);
    sprintf(b, "Deliveries: %d     Earned: $%d     Tips: $%d", dayDeliv, dayEarn, dayTips); txtmid(0, cx, y0 + 350, b, 1, 1, 1);
    sprintf(b, "Fines: $%d     Crashes: %d", dayFines, dayCrash); txtmid(0, cx, y0 + 324, b, 1, 0.7f, 0.6f);
    sprintf(b, "Cold: %d   Expired: %d   Lost in vehicle: %d", dayCold, dayExpired, dayLost); txtmid(0, cx, y0 + 298, b, 0.8f, 0.8f, 0.8f);
    sprintf(b, "Best day $%d      Wallet $%d", sv.bestDay, sv.money); txtmid(1, cx, y0 + 240, b, 0.5f, 1, 0.5f);
    txtmid(0, cx, y0 + 190, "Spend your money on new vehicles and upgrades in the garage.", 0.85f, 0.85f, 0.95f);
    if (button(0, cx - 160, y0 + 100, 320, 56, "GARAGE", 1, 1)) { uiMsg[0] = 0; goState(ST_GARAGE); }
    if (button(1, cx - 160, y0 + 30, 320, 56, "MAIN MENU", 1, 1)) goState(ST_MENU);
}

static void render(void)
{
    computeLighting();
    uiCount = 0;
    renderScene();
    begin2D();
    switch (state) {
    case ST_MENU: screenMenu(); break;
    case ST_CONTROLS: screenControls(); break;
    case ST_RESET: screenReset(); break;
    case ST_GARAGE: screenGarage(); break;
    case ST_PLAY: drawHUD(); break;
    case ST_PAUSE: drawHUD(); screenPause(); break;
    case ST_SUMMARY: screenSummary(); break;
    }
    uiPrevCount = uiCount;
    if (uiSel >= uiCount && uiCount > 0) uiSel = uiCount - 1;
    mouseClick = 0;
}

/* ------------------------------------------------------------ Win32 / WGL */
#ifndef FD_TEST
typedef BOOL(WINAPI* PFNSWAPINT)(int);

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_SIZE: winW = LOWORD(l); winH = HIWORD(l); return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (w < 256) { if (!(l & 0x40000000)) pressed[w] = 1; keys[w] = 1; }
        if (m == WM_SYSKEYDOWN && w != VK_F10) return 0;
        break;
    case WM_KEYUP: case WM_SYSKEYUP: if (w < 256) keys[w] = 0; return 0;
    case WM_KILLFOCUS: memset(keys, 0, sizeof keys); return 0;
    case WM_MOUSEWHEEL: wheelDelta += (float)((short)HIWORD(w)) / 120.0f; return 0;
    case WM_MOUSEMOVE: mouseX = (short)LOWORD(l); mouseY = winH - (short)HIWORD(l); mouseMoved = 1; return 0;
    case WM_LBUTTONDOWN: mouseX = (short)LOWORD(l); mouseY = winH - (short)HIWORD(l); mouseClick = 1; return 0;
    case WM_CLOSE: running = 0; return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static void makeFont(int idx, int size, int weight)
{
    HFONT f; TEXTMETRICA tm;
    f = CreateFontA(-size, 0, 0, 0, weight, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, "Consolas");
    SelectObject(hdc, f); GetTextMetricsA(hdc, &tm);
    fontW[idx] = tm.tmAveCharWidth; fontBase[idx] = glGenLists(96);
    wglUseFontBitmapsA(hdc, 32, 96, fontBase[idx]);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmd, int show)
{
    WNDCLASSA wc; RECT rc = { 0, 0, 1280, 720 }; PIXELFORMATDESCRIPTOR pfd; int pf;
    LARGE_INTEGER freq, t0, t1; MSG msg; PFNSWAPINT swapInt;
    (void)hPrev; (void)cmd; (void)show;

    memset(&wc, 0, sizeof wc);
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW; wc.lpfnWndProc = WndProc; wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.lpszClassName = "RushOrderWnd";
    RegisterClassA(&wc);
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowA("RushOrderWnd", "RUSH ORDER", WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                         rc.right - rc.left, rc.bottom - rc.top, NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;
    hdc = GetDC(hwnd);
    memset(&pfd, 0, sizeof pfd);
    pfd.nSize = sizeof pfd; pfd.nVersion = 1; pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA; pfd.cColorBits = 32; pfd.cDepthBits = 24; pfd.iLayerType = PFD_MAIN_PLANE;
    pf = ChoosePixelFormat(hdc, &pfd);
    if (!pf || !SetPixelFormat(hdc, pf, &pfd)) { MessageBoxA(NULL, "No suitable pixel format", "RUSH ORDER", MB_OK); return 1; }
    hrc = wglCreateContext(hdc);
    if (!hrc || !wglMakeCurrent(hdc, hrc)) { MessageBoxA(NULL, "Could not create OpenGL context", "RUSH ORDER", MB_OK); return 1; }
    swapInt = (PFNSWAPINT)(void*)wglGetProcAddress("wglSwapIntervalEXT");
    if (swapInt) swapInt(1);

    makeFont(0, 16, FW_BOLD); makeFont(1, 26, FW_BOLD); makeFont(2, 72, FW_BOLD);
    loadGame(); genMap(); buildLists();
    rs = (unsigned)GetTickCount() | 1u; genSites(sv.days); initTraffic(); initPeds();
    gSel = clampi(sv.lastVeh, 0, NV - 1); curVeh = gSel; ef = effStats(curVeh);
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);

    while (running) {
        float dt;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) running = 0;
            TranslateMessage(&msg); DispatchMessageA(&msg);
        }
        QueryPerformanceCounter(&t1);
        dt = (float)((double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart); t0 = t1;
        if (dt > 0.05f) dt = 0.05f;
        update(dt);
        if (winW > 0 && winH > 0) { render(); SwapBuffers(hdc); } else Sleep(30);
        memset(pressed, 0, sizeof pressed); mouseMoved = 0;
    }
    saveGame();
    wglMakeCurrent(NULL, NULL); wglDeleteContext(hrc); ReleaseDC(hwnd, hdc); DestroyWindow(hwnd);
    return 0;
}
#endif
