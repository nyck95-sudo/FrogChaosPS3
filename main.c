// SAPO 3D - Passo 1 (PS3 homebrew / PSL1GHT)
// Renderizador 3D por software (poligonos preenchidos) + fisica simples.
// Controles: analogico esquerdo = andar | analogico direito = camera | X = pular
// NAO TESTADO no console: compile e me mande os erros, se houver.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <malloc.h>
#include <unistd.h>

#include <ppu-types.h>
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <io/pad.h>

#define HOST_SIZE (32 * 1024 * 1024)
#define CB_SIZE   (0x100000)
#define NEAR      0.1f
#define DT        (1.0f / 60.0f)

typedef struct { float x, y, z; } V3;
typedef struct { int width, height; uint32_t *ptr; uint32_t offset; } buffer;
typedef struct { V3 c, h; uint32_t col; } Box;                 // caixa do mundo (alinhada aos eixos)
typedef struct { V3 c, h; float yaw; uint32_t col; float d; } RBox; // caixa para desenhar

static gcmContextData *context;
static videoResolution res;
static buffer *buffers[2];
static int W, H, curBuf = 0;
static uint32_t *fb;
static int running = 1;

// ---------------------------------------------------------------- video
static void waitFlip(void) {
    while (gcmGetFlipStatus() != 0) usleep(200);
    gcmResetFlipStatus();
}

static int flip(s32 id) {
    if (gcmSetFlip(context, id) == 0) {
        rsxFlushBuffer(context);
        gcmSetWaitFlip(context);
        return 1;
    }
    return 0;
}

static void makeBuffer(buffer *b, int w, int h, int id) {
    b->width = w;
    b->height = h;
    b->ptr = (uint32_t *)rsxMemalign(64, w * h * 4);
    rsxAddressToOffset(b->ptr, &b->offset);
    gcmSetDisplayBuffer(id, b->offset, w * 4, w, h);
}

static void initScreen(void) {
    void *host = memalign(1024 * 1024, HOST_SIZE);
    rsxInit(&context, CB_SIZE, HOST_SIZE, host);

    videoState state;
    videoGetState(0, 0, &state);
    videoGetResolution(state.displayMode.resolution, &res);

    videoConfiguration vc;
    memset(&vc, 0, sizeof(vc));
    vc.resolution = state.displayMode.resolution;
    vc.format = VIDEO_BUFFER_FORMAT_XRGB;
    vc.pitch = res.width * 4;
    vc.aspect = state.displayMode.aspect;
    videoConfigure(0, &vc, NULL, 0);
    videoGetState(0, 0, &state);

    gcmSetFlipMode(GCM_FLIP_VSYNC);
    W = res.width;
    H = res.height;

    for (int i = 0; i < 2; i++) {
        buffers[i] = (buffer *)malloc(sizeof(buffer));
        makeBuffer(buffers[i], W, H, i);
    }
    gcmResetFlipStatus();
    flip(1);
}

static void sysutil_cb(u64 status, u64 param, void *usrdata) {
    (void)param; (void)usrdata;
    if (status == SYSUTIL_EXIT_GAME) running = 0;
}

// ---------------------------------------------------------------- matematica / camera
static V3 camPos, camR, camU, camF;
static float camYaw = 0.0f, camPitch = 0.5f;

static float dot3(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 sub3(V3 a, V3 b) { V3 r = { a.x - b.x, a.y - b.y, a.z - b.z }; return r; }
static V3 cross3(V3 a, V3 b) {
    V3 r = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
    return r;
}
static V3 norm3(V3 a) {
    float l = sqrtf(dot3(a, a));
    if (l < 1e-6f) return a;
    V3 r = { a.x / l, a.y / l, a.z / l };
    return r;
}

static void setCamera(V3 target, float dist) {
    V3 f = { sinf(camYaw) * cosf(camPitch), -sinf(camPitch), cosf(camYaw) * cosf(camPitch) };
    camF = norm3(f);
    camPos.x = target.x - camF.x * dist;
    camPos.y = target.y - camF.y * dist;
    camPos.z = target.z - camF.z * dist;
    V3 up = { 0, 1, 0 };
    camR = norm3(cross3(up, camF));
    camU = cross3(camF, camR);
}

// ---------------------------------------------------------------- rasterizacao
static uint32_t shade(uint32_t col, float b) {
    if (b > 1.0f) b = 1.0f;
    uint32_t r = (uint32_t)(((col >> 16) & 255) * b);
    uint32_t g = (uint32_t)(((col >> 8) & 255) * b);
    uint32_t bl = (uint32_t)((col & 255) * b);
    return (r << 16) | (g << 8) | bl;
}

static void fillPoly(float *sx, float *sy, int n, uint32_t col) {
    float miny = 1e9f, maxy = -1e9f;
    for (int i = 0; i < n; i++) {
        if (sy[i] < miny) miny = sy[i];
        if (sy[i] > maxy) maxy = sy[i];
    }
    int y0 = (int)ceilf(miny), y1 = (int)floorf(maxy);
    if (y0 < 0) y0 = 0;
    if (y1 > H - 1) y1 = H - 1;
    for (int y = y0; y <= y1; y++) {
        float xl = 1e9f, xr = -1e9f;
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            float ya = sy[i], yb = sy[j];
            if ((ya <= y && yb > y) || (yb <= y && ya > y)) {
                float t = (y - ya) / (yb - ya);
                float x = sx[i] + t * (sx[j] - sx[i]);
                if (x < xl) xl = x;
                if (x > xr) xr = x;
            }
        }
        if (xl > xr) continue;
        int a = (int)ceilf(xl), b = (int)floorf(xr);
        if (a < 0) a = 0;
        if (b > W - 1) b = W - 1;
        uint32_t *row = fb + y * W;
        for (int x = a; x <= b; x++) row[x] = col;
    }
}

// desenha um poligono 3D convexo (ate 4 vertices) com recorte no plano near
static void poly3d(V3 *p, int n, uint32_t col) {
    float cx[4], cy[4], cz[4];
    for (int i = 0; i < n; i++) {
        V3 d = sub3(p[i], camPos);
        cx[i] = dot3(d, camR);
        cy[i] = dot3(d, camU);
        cz[i] = dot3(d, camF);
    }
    float ox[8], oy[8], oz[8];
    int m = 0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        int inA = cz[i] >= NEAR, inB = cz[j] >= NEAR;
        if (inA) { ox[m] = cx[i]; oy[m] = cy[i]; oz[m] = cz[i]; m++; }
        if (inA != inB) {
            float t = (NEAR - cz[i]) / (cz[j] - cz[i]);
            ox[m] = cx[i] + t * (cx[j] - cx[i]);
            oy[m] = cy[i] + t * (cy[j] - cy[i]);
            oz[m] = NEAR;
            m++;
        }
    }
    if (m < 3) return;
    float foc = H * 1.2f;
    float sx[8], sy[8];
    for (int i = 0; i < m; i++) {
        sx[i] = W * 0.5f + ox[i] / oz[i] * foc;
        sy[i] = H * 0.5f - oy[i] / oz[i] * foc;
    }
    fillPoly(sx, sy, m, col);
}

static void drawRBox(const RBox *b) {
    float cs = cosf(b->yaw), sn = sinf(b->yaw);
    V3 E[3] = { { cs, 0, -sn }, { 0, 1, 0 }, { sn, 0, cs } };
    float h[3] = { b->h.x, b->h.y, b->h.z };
    V3 L = norm3((V3){ 0.4f, 0.8f, 0.3f });
    for (int a = 0; a < 3; a++) {
        for (int s = -1; s <= 1; s += 2) {
            int u = (a + 1) % 3, v = (a + 2) % 3;
            V3 n = { E[a].x * s, E[a].y * s, E[a].z * s };
            V3 fc = { b->c.x + n.x * h[a], b->c.y + n.y * h[a], b->c.z + n.z * h[a] };
            if (dot3(n, sub3(camPos, fc)) <= 0) continue; // face de tras
            static const int su[4] = { -1, 1, 1, -1 };
            static const int sv[4] = { -1, -1, 1, 1 };
            V3 q[4];
            for (int k = 0; k < 4; k++) {
                q[k].x = fc.x + su[k] * h[u] * E[u].x + sv[k] * h[v] * E[v].x;
                q[k].y = fc.y + su[k] * h[u] * E[u].y + sv[k] * h[v] * E[v].y;
                q[k].z = fc.z + su[k] * h[u] * E[u].z + sv[k] * h[v] * E[v].z;
            }
            float l = dot3(n, L);
            if (l < 0) l = 0;
            poly3d(q, 4, shade(b->col, 0.45f + 0.55f * l));
        }
    }
}

static int cmpFar(const void *a, const void *b) {
    float da = ((const RBox *)a)->d, db = ((const RBox *)b)->d;
    return (da < db) - (da > db); // mais distante primeiro
}

// ---------------------------------------------------------------- mundo e sapo
static Box world[] = {
    { {  6, 0.75f,  6 }, { 1.5f, 0.75f, 1.5f }, 0xB5651D },
    { { -6, 1.50f,  4 }, { 2.0f, 1.50f, 2.0f }, 0x8B5A2B },
    { {  0, 0.50f, 10 }, { 1.0f, 0.50f, 1.0f }, 0xC08040 },
    { {  0, 1.00f, 13 }, { 1.0f, 1.00f, 1.0f }, 0xC08040 },
    { {  0, 1.50f, 16 }, { 1.0f, 1.50f, 1.0f }, 0xC08040 },
    { { -10, 0.25f, -8 }, { 3.0f, 0.25f, 3.0f }, 0x4682B4 },
    /* Cidade: blocos de predios e casas */
    { { 12, 2.0f, 8 }, { 2.2f, 2.0f, 2.0f }, 0xB8A28A },
    { { 18, 3.0f, 13 }, { 2.5f, 3.0f, 2.2f }, 0x9C9FA8 },
    { { 24, 1.5f, 7 }, { 2.0f, 1.5f, 2.0f }, 0xD0B080 },
    { { 10, 1.1f, -5 }, { 1.7f, 1.1f, 1.7f }, 0xC87955 },
    { { 17, 1.4f, -7 }, { 1.8f, 1.4f, 1.8f }, 0xD6C49A },
    /* Fazenda: celeiro e silos */
    { { -22, 1.5f, 18 }, { 3.0f, 1.5f, 3.5f }, 0xA94432 },
    { { -28, 2.0f, 23 }, { 1.1f, 2.0f, 1.1f }, 0xD0D0C0 },
    { { -17, 1.0f, 28 }, { 2.0f, 1.0f, 2.0f }, 0xC69A54 },
    { { -35, 0.8f, 12 }, { 1.4f, 0.8f, 1.4f }, 0xC69A54 },
    /* Praia: rochas e quiosque */
    { { 32, 0.8f, -20 }, { 2.0f, 0.8f, 1.6f }, 0xB9A17A },
    { { 39, 1.1f, -27 }, { 1.8f, 1.1f, 1.8f }, 0xD6B36A },
    { { 28, 1.2f, -31 }, { 2.0f, 1.2f, 1.5f }, 0xA96B42 },
};
#define NWORLD ((int)(sizeof(world) / sizeof(world[0])))

#define FROG_RX 0.4f
#define FROG_H  0.7f

static V3 fp = { 0, 0, 0 }, fv = { 0, 0, 0 };
static float fyaw = 0.0f;
static int onGround = 1;
static int fartCooldown = 0;
static int fartFrames = 0;
static int knockedDown = 0;
static int inCar = 0;
static V3 carPos = { 7.0f, 0.0f, 2.0f };
static float carYaw = 0.0f;
static int talkFrames = 0;
static int talkingNpc = -1;

typedef struct { V3 p; uint32_t color; } NPC;
static NPC npcs[] = {
    {{ 8,0, 12},0xD88B55}, {{14,0, 3},0x4B82C4}, {{21,0,16},0xD8C34B},
    {{-18,0,16},0xC94D3D}, {{-27,0,27},0xE0D6B8}, {{-34,0,8},0x4E9A66},
    {{31,0,-17},0xD85C8B}, {{40,0,-24},0x4A9EB5}, {{-5,0,-12},0xA16BC4},
    {{3,0,24},0xD6A64A}, {{25,0,0},0x7D9A54}, {{-12,0,-22},0xB7B7B7}
};
#define NNPC ((int)(sizeof(npcs)/sizeof(npcs[0])))

static int hits(V3 p) {
    for (int i = 0; i < NWORLD; i++) {
        Box *b = &world[i];
        if (fabsf(p.x - b->c.x) < b->h.x + FROG_RX &&
            fabsf(p.z - b->c.z) < b->h.z + FROG_RX &&
            p.y + FROG_H > b->c.y - b->h.y &&
            p.y < b->c.y + b->h.y) return 1;
    }
    return 0;
}

static void updateFrog(float mx, float mz, int jumpPressed) {
    /* Caido: permanece no chao ate X. Dentro do carro, o sapo nao anda a pe. */
    if (knockedDown) {
        fv.x = fv.z = fv.y = 0.0f;
        if (jumpPressed) { knockedDown = 0; onGround = 1; }
        return;
    }
    if (inCar) return;
    // direcao relativa a camera
    V3 fwd = { sinf(camYaw), 0, cosf(camYaw) };
    V3 right = { cosf(camYaw), 0, -sinf(camYaw) };
    V3 dir = { fwd.x * mz + right.x * mx, 0, fwd.z * mz + right.z * mx };
    float len = sqrtf(dir.x * dir.x + dir.z * dir.z);
    float tvx = 0, tvz = 0;
    if (len > 0.01f) {
        if (len > 1.0f) { dir.x /= len; dir.z /= len; }
        tvx = dir.x * 6.0f;
        tvz = dir.z * 6.0f;
        fyaw = atan2f(dir.x, dir.z);
    }
    float k = (onGround ? 15.0f : 3.0f) * DT;
    if (k > 1.0f) k = 1.0f;
    fv.x += (tvx - fv.x) * k;
    fv.z += (tvz - fv.z) * k;

    if (jumpPressed && onGround) { fv.y = 9.0f; onGround = 0; }
    fv.y -= 22.0f * DT;

    V3 n = fp;
    n.x += fv.x * DT;
    if (!hits(n)) fp.x = n.x; else fv.x = 0;
    n = fp;
    n.z += fv.z * DT;
    if (!hits(n)) fp.z = n.z; else fv.z = 0;

    n = fp;
    n.y += fv.y * DT;
    onGround = 0;
    if (n.y <= 0.0f) { fp.y = 0.0f; fv.y = 0; onGround = 1; }
    else if (!hits(n)) fp.y = n.y;
    else { if (fv.y < 0) onGround = 1; fv.y = 0; }
}

static int addFrogParts(RBox *out, int n) {
    // Sapo cartunesco barrigudo, inspirado em jogos de sandbox de sapos.
    // Modelo original low-poly feito com pecas rigidas; nao usa assets do Amazing Frog.
    static const struct { float lx, ly, lz, hx, hy, hz; uint32_t col; } parts[] = {
        // tronco robusto e barriga oval integrada ao peito, sem formato de bola
        {  0.00f, 0.78f, -0.015f, 0.46f, 0.48f, 0.37f, 0x459D3D },
        {  0.00f, 0.72f,  0.315f, 0.34f, 0.36f, 0.105f,0xE8E4C5 },
        {  0.00f, 0.49f,  0.285f, 0.29f, 0.17f, 0.085f,0xE8E4C5 },
        // pescoco claramente separado do tronco e cabeca larga
        {  0.00f, 1.28f,  0.005f,0.24f, 0.23f, 0.23f, 0x459D3D },
        {  0.00f, 1.57f,  0.075f,0.40f, 0.29f, 0.34f, 0x55B84A },
        { -0.27f,1.51f,  0.17f, 0.16f, 0.16f, 0.19f, 0x55B84A },
        {  0.27f,1.51f,  0.17f, 0.16f, 0.16f, 0.19f, 0x55B84A },
        {  0.00f,1.39f,  0.405f,0.25f, 0.08f, 0.10f, 0x397F35 },
        // olhos saltados
        { -0.235f,1.84f, 0.275f,0.16f, 0.19f, 0.15f, 0xF7F5E8 },
        {  0.235f,1.84f, 0.275f,0.16f, 0.19f, 0.15f, 0xF7F5E8 },
        { -0.235f,1.84f, 0.415f,0.07f, 0.11f, 0.05f, 0x171717 },
        {  0.235f,1.84f, 0.415f,0.07f, 0.11f, 0.05f, 0x171717 },
        // bracos largos e fortes, com antebracos e maos grandes
        { -0.47f,1.12f,  0.015f,0.21f, 0.24f, 0.22f,0x459D3D },
        {  0.47f,1.12f,  0.015f,0.21f, 0.24f, 0.22f,0x459D3D },
        { -0.68f,0.78f,  0.075f,0.18f, 0.27f, 0.18f,0x459D3D },
        {  0.68f,0.78f,  0.075f,0.18f, 0.27f, 0.18f,0x459D3D },
        { -0.70f,0.49f,  0.15f,0.20f, 0.13f, 0.20f,0x55B84A },
        {  0.70f,0.49f,  0.15f,0.20f, 0.13f, 0.20f,0x55B84A },
        // pernas longas e grossas, com canelas e pes largos de sapo
        { -0.29f,0.40f, -0.19f,0.22f, 0.22f, 0.23f,0x397F35 },
        {  0.29f,0.40f, -0.19f,0.22f, 0.22f, 0.23f,0x397F35 },
        { -0.32f,0.18f,  0.015f,0.16f, 0.20f, 0.16f,0x459D3D },
        {  0.32f,0.18f,  0.015f,0.16f, 0.20f, 0.16f,0x459D3D },
        { -0.32f,0.065f,0.23f,0.16f, 0.065f,0.27f,0x55B84A },
        {  0.32f,0.065f,0.23f,0.16f, 0.065f,0.27f,0x55B84A }
    };    float cs = cosf(fyaw), sn = sinf(fyaw);
    for (int i = 0; i < (int)(sizeof(parts) / sizeof(parts[0])); i++) {
        RBox *r = &out[n++];
        if (knockedDown) {
            /* Pose deitado: gira o conjunto para uma silhueta horizontal. */
            r->c.x = fp.x + parts[i].lx * cs + parts[i].ly * sn;
            r->c.z = fp.z - parts[i].lx * sn + parts[i].ly * cs;
            r->c.y = fp.y + parts[i].lz + 0.24f;
            r->h.x = parts[i].hx; r->h.y = parts[i].hz; r->h.z = parts[i].hy;
            r->yaw = fyaw;
        } else {
            r->c.x = fp.x + parts[i].lx * cs + parts[i].lz * sn;
            r->c.z = fp.z - parts[i].lx * sn + parts[i].lz * cs;
            r->c.y = fp.y + parts[i].ly;
            r->h.x = parts[i].hx; r->h.y = parts[i].hy; r->h.z = parts[i].hz;
            r->yaw = fyaw;
        }
        r->col = parts[i].col;
    }
    return n;
}

// ---------------------------------------------------------------- render
static void render(void) {
    // ceu
    for (int y = 0; y < H; y++) {
        float t = (float)y / H;
        uint32_t c = ((uint32_t)(90 + 90 * t) << 16) | ((uint32_t)(150 + 80 * t) << 8) | 235;
        uint32_t *row = fb + y * W;
        for (int x = 0; x < W; x++) row[x] = c;
    }
    // chao (xadrez)
    const float T = 4.0f;
    int ix = (int)floorf(fp.x / T), iz = (int)floorf(fp.z / T);
    for (int i = -9; i <= 9; i++) {
        for (int j = -9; j <= 9; j++) {
            float x0 = (ix + i) * T, z0 = (iz + j) * T;
            V3 q[4] = { { x0, 0, z0 }, { x0 + T, 0, z0 }, { x0 + T, 0, z0 + T }, { x0, 0, z0 + T } };
            float cx = x0 + T * 0.5f, cz = z0 + T * 0.5f;
            uint32_t tile;
            if (cx > 48.0f && cz < -12.0f) tile = 0x287FB8;       /* mar */
            else if (cx > 26.0f && cz < -12.0f) tile = 0xD9C184;  /* areia */
            else if (cx < -12.0f && cz > 5.0f) tile = 0x78A84A;  /* fazenda */
            else if (cx > 7.0f && cx < 27.0f && cz > -10.0f && cz < 20.0f) tile = 0x777777; /* cidade */
            else tile = ((ix + i + iz + j) & 1) ? 0x5DAA4A : 0x4F9A3E;
            poly3d(q, 4, tile);
        }
    }
    // objetos (caixas + sapo), do mais distante para o mais proximo
    RBox list[NWORLD + NNPC * 3 + 80];
    int n = 0;
    for (int i = 0; i < NWORLD; i++) {
        list[n].c = world[i].c; list[n].h = world[i].h;
        list[n].yaw = 0; list[n].col = world[i].col;
        n++;
    }
    n = addFrogParts(list, n);
    /* NPCs: personagens coloridos espalhados pelas tres regioes. */
    for (int k = 0; k < NNPC; k++) {
        RBox *a = &list[n++];
        a->c = (V3){npcs[k].p.x, 0.72f, npcs[k].p.z};
        a->h = (V3){0.30f,0.48f,0.25f}; a->yaw = 0; a->col = npcs[k].color;
        a = &list[n++];
        a->c = (V3){npcs[k].p.x, 1.34f, npcs[k].p.z};
        a->h = (V3){0.25f,0.25f,0.25f}; a->yaw = 0; a->col = 0xE8C9A8;
        a = &list[n++];
        a->c = (V3){npcs[k].p.x, 1.38f, npcs[k].p.z + 0.20f};
        a->h = (V3){0.06f,0.06f,0.06f}; a->yaw = 0; a->col = 0x202020;
    }
    /* Carro dirigivel: carroceria e quatro rodas simplificadas. */
    RBox *car = &list[n++];
    car->c = (inCar ? carPos : (V3){7.0f,0.62f,2.0f});
    car->h = (V3){1.15f,0.42f,0.62f}; car->yaw = carYaw; car->col = 0xC83B32;
    car = &list[n++]; car->c = (V3){(inCar?carPos.x:7.0f)+sinf(carYaw)*0.05f,(inCar?carPos.y:0)+1.02f,(inCar?carPos.z:2.0f)};
    car->h = (V3){0.62f,0.28f,0.48f}; car->yaw = carYaw; car->col = 0x8CC4D8;
    for (int w=0;w<4;w++) {
        float sx=(w&1)?0.78f:-0.78f, sz=(w&2)?0.43f:-0.43f;
        car=&list[n++]; car->c.x=(inCar?carPos.x:7.0f)+sx*cosf(carYaw)+sz*sinf(carYaw);
        car->c.z=(inCar?carPos.z:2.0f)-sx*sinf(carYaw)+sz*cosf(carYaw);
        car->c.y=0.28f; car->h=(V3){0.22f,0.28f,0.16f}; car->yaw=carYaw; car->col=0x222222;
    }
    /* Nuvem verde de peido automatico: aparece por alguns instantes a cada 5 segundos.
    if (fartFrames > 0) {
        static const float smoke[4][4] = {
            { -0.28f, 0.62f, -0.78f, 0.22f },
            {  0.02f, 0.78f, -0.92f, 0.25f },
            {  0.30f, 0.60f, -0.80f, 0.19f },
            {  0.02f, 0.48f, -1.05f, 0.17f }
        };
        float cs = cosf(fyaw), sn = sinf(fyaw);
        for (int j = 0; j < 4; j++) {
            RBox *r = &list[n++];
            r->c.x = fp.x + smoke[j][0] * cs + smoke[j][2] * sn;
            r->c.z = fp.z - smoke[j][0] * sn + smoke[j][2] * cs;
            r->c.y = fp.y + smoke[j][1];
            r->h.x = smoke[j][3]; r->h.y = smoke[j][3]; r->h.z = smoke[j][3];
            r->yaw = fyaw; r->col = 0x70D83B;
        }
    }
    for (int i = 0; i < n; i++) {
        V3 d = sub3(list[i].c, camPos);
        list[i].d = dot3(d, d);
    }
    qsort(list, n, sizeof(RBox), cmpFar);
    for (int i = 0; i < n; i++) drawRBox(&list[i]);
}

// ---------------------------------------------------------------- main
int main(int argc, const char *argv[]) {
    (void)argc; (void)argv;
    initScreen();
    ioPadInit(7);
    sysUtilRegisterCallback(0, sysutil_cb, NULL);

    int prevCross = 0;
    while (running) {
        sysUtilCheckCallback();

        padInfo pi;
        padData pd;
        float lx = 0, ly = 0, rx = 0, ry = 0;
        int cross = 0, triangle = 0;
        ioPadGetInfo(&pi);
        for (int i = 0; i < MAX_PADS; i++) {
            if (pi.status[i]) {
                ioPadGetData(i, &pd);
                lx = ((int)pd.ANA_L_H - 128) / 128.0f;
                ly = (128 - (int)pd.ANA_L_V) / 128.0f;
                rx = ((int)pd.ANA_R_H - 128) / 128.0f;
                ry = (128 - (int)pd.ANA_R_V) / 128.0f;
                cross = pd.BTN_CROSS;
                triangle = pd.BTN_TRIANGLE;
                break;
            }
        }
        if (fabsf(lx) < 0.2f) lx = 0;
        if (fabsf(ly) < 0.2f) ly = 0;
        if (fabsf(rx) < 0.2f) rx = 0;
        if (fabsf(ry) < 0.2f) ry = 0;

        camYaw += rx * 2.2f * DT;
        camPitch += -ry * 1.2f * DT;
        if (camPitch < 0.15f) camPitch = 0.15f;
        if (camPitch > 1.2f) camPitch = 1.2f;

        int jumpPressed = cross && !prevCross;
        /* Triangulo: entrar/sair do carro ou conversar com NPC proximo. */
        static int prevTriangle = 0;
        if (triangle && !prevTriangle && !knockedDown) {
            if (inCar) { inCar = 0; fp.x = carPos.x + 1.8f; fp.z = carPos.z; }
            else {
                float dc = sqrtf((fp.x-7.0f)*(fp.x-7.0f)+(fp.z-2.0f)*(fp.z-2.0f));
                if (dc < 3.2f) inCar = 1;
                else {
                    talkingNpc = -1;
                    for (int k=0;k<NNPC;k++) {
                        float d=sqrtf((fp.x-npcs[k].p.x)*(fp.x-npcs[k].p.x)+(fp.z-npcs[k].p.z)*(fp.z-npcs[k].p.z));
                        if (d < 2.2f) { talkingNpc=k; talkFrames=180; break; }
                    }
                }
            }
        }
        prevTriangle = triangle;
        if (inCar) {
            carYaw += lx * 1.8f * DT;
            carPos.x += sinf(carYaw) * ly * 9.0f * DT;
            carPos.z += cosf(carYaw) * ly * 9.0f * DT;
            fp = carPos;
            camYaw += rx * 2.2f * DT;
        } else {
            updateFrog(lx, ly, jumpPressed);
        }
        if (talkFrames > 0) talkFrames--;
        /* 300 quadros a 60 FPS = cinco segundos. O peido derruba o sapo. */
        fartCooldown++;
        if (fartCooldown >= 300) {
            fartCooldown = 0; fartFrames = 45;
            if (inCar) { inCar = 0; fp = carPos; }
            knockedDown = 1; fv.x = fv.y = fv.z = 0;
        } else if (fartFrames > 0) fartFrames--;
        prevCross = cross;

        V3 target = { fp.x, fp.y + (knockedDown ? 0.25f : 0.6f), fp.z };
        setCamera(target, 7.0f);

        waitFlip();
        fb = buffers[curBuf]->ptr;
        render();
        flip(curBuf);
        curBuf ^= 1;
    }

    gcmSetWaitFlip(context);
    rsxFinish(context, 1);
    return 0;
}
