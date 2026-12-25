// Demo de piso 80x80 m con textura de musgo, primera persona, físicas simples.
// Nota: escrito sin compilar en hardware. Si falla algo, pasá el error exacto.
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <math.h>

// ---- Mundo ----
#define FLOOR_HALF   40.0f          // piso de 80x80 m: de -40 a +40
#define TILE_M        4.0f          // la textura se repite cada 4 m
#define TILES        ((int)(2.0f * FLOOR_HALF / TILE_M))   // 20
#define SUB           2             // subdivisiones por tile (quads = TILES^2 * SUB^2)

// ---- Jugador / física ----
#define EYE_H         1.7f          // altura de ojos (m)
#define WALK_ACC     30.0f          // aceleración (m/s²)
#define MAX_WALK      4.0f          // velocidad máxima caminando (m/s)
#define MAX_RUN       7.0f          // velocidad máxima corriendo (m/s)
#define FRICTION      8.0f          // frenado al soltar el stick
#define GRAVITY       9.8f          // m/s²
#define JUMP_V        4.2f          // velocidad inicial de salto (m/s)
#define PLAYER_R      0.4f          // radio del jugador (m)
#define MOUSE_SENS    2.0f          // rad/s con el stick derecho
#define DEADZONE      0.15f
#define DT            (1.0f / 60.0f)
#define NEAR_Z        0.2f

// Tamaño del CAMPO DE VISIÓN: 70 grados
#define FOV_HALF_DEG 35.0f

static GSGLOBAL *gsGlobal;
static GSTEXTURE suelo;
static float F;                     // distancia focal en píxeles

// Estado del jugador
static float px_ = 0.0f, py_ = EYE_H, pz_ = 0.0f;   // posición
static float vx = 0.0f, vy = 0.0f, vz = 0.0f;        // velocidad
static float yaw = 0.0f, pitch = 0.0f;
static int onGround = 1;

// Trigonometría de la cámara, calculada una vez por frame
static float cYaw, sYaw, cPitch, sPitch;

static char padBuf[256] __attribute__((aligned(64)));

static void loadModules(void) {
    SifInitRpc(0);
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0);
    padPortOpen(0, 0, padBuf);
}

static float axis(unsigned char v) {
    float f = ((float)v - 128.0f) / 128.0f;
    if (f > -DEADZONE && f < DEADZONE) return 0.0f;
    return f;
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// Movimiento con aceleración y fricción, colisión con bordes y salto.
static void update(void) {
    struct padButtonStatus b;
    float lx = 0, ly = 0, rx = 0, ry = 0;
    int jump = 0, run = 0;

    if (padRead(0, 0, &b) != 0) {
        lx = axis(b.ljoy_h);
        ly = axis(b.ljoy_v);
        rx = axis(b.rjoy_h);
        ry = axis(b.rjoy_v);
        jump = (b.btns & PAD_CROSS) == 0;   // X (activo en bajo)
        run  = (b.btns & PAD_R1) == 0;      // R1 (activo en bajo)
    }

    // Mirada
    yaw   += rx * MOUSE_SENS * DT;
    pitch -= ry * MOUSE_SENS * DT;
    pitch = clampf(pitch, -1.2f, 1.2f);

    cYaw = cosf(yaw);   sYaw = sinf(yaw);
    cPitch = cosf(pitch); sPitch = sinf(pitch);

    // Dirección deseada: adelante = dirección de la mirada (en plano XZ)
    float fwdX = sYaw,  fwdZ = cYaw;
    float rgtX = cYaw,  rgtZ = -sYaw;
    float wantX = fwdX * (-ly) + rgtX * lx;
    float wantZ = fwdZ * (-ly) + rgtZ * lx;

    float maxSpeed = run ? MAX_RUN : MAX_WALK;
    float len = sqrtf(wantX * wantX + wantZ * wantZ);
    if (len > 1.0f) { wantX /= len; wantZ /= len; }

    if (len > 0.01f) {
        // Aceleración hacia la velocidad deseada
        vx += (wantX * maxSpeed - vx) * clampf(WALK_ACC * DT / maxSpeed, 0, 1);
        vz += (wantZ * maxSpeed - vz) * clampf(WALK_ACC * DT / maxSpeed, 0, 1);
    } else {
        // Fricción al soltar el stick
        float k = clampf(FRICTION * DT, 0, 1);
        vx -= vx * k;
        vz -= vz * k;
    }

    // Gravedad y salto
    if (jump && onGround) {
        vy = JUMP_V;
        onGround = 0;
    }
    vy -= GRAVITY * DT;

    // Integración
    px_ += vx * DT;
    pz_ += vz * DT;
    py_ += vy * DT;

    // Suelo: el jugador apoya en y = EYE_H
    if (py_ <= EYE_H) {
        py_ = EYE_H;
        vy = 0.0f;
        onGround = 1;
    }

    // Bordes del piso (choque contra una pared invisible con rebote suave)
    const float lim = FLOOR_HALF - PLAYER_R;
    if (px_ >  lim) { px_ =  lim; vx = -vx * 0.2f; }
    if (px_ < -lim) { px_ = -lim; vx = -vx * 0.2f; }
    if (pz_ >  lim) { pz_ =  lim; vz = -vz * 0.2f; }
    if (pz_ < -lim) { pz_ = -lim; vz = -vz * 0.2f; }
}

// Proyección 3D -> pantalla. Devuelve 0 si el punto está detrás de la cámara.
static int project(float wx, float wz, float *sx, float *sy) {
    float dx = wx - px_;
    float dy = 0.0f - py_;
    float dz = wz - pz_;

    // Rotación por yaw (alrededor de Y)
    float x1 = dx * cYaw - dz * sYaw;
    float z1 = dx * sYaw + dz * cYaw;

    // Rotación por pitch (alrededor de X)
    float y2 = dy * cPitch - z1 * sPitch;
    float z2 = dy * sPitch + z1 * cPitch;

    if (z2 < NEAR_Z) return 0;

    *sx = gsGlobal->Width  / 2.0f + F * x1 / z2;
    *sy = gsGlobal->Height / 2.0f - F * y2 / z2;
    return 1;
}

static void drawFloor(void) {
    const float s  = TILE_M / SUB;
    const float tw = (float)suelo.Width;
    const float th = (float)suelo.Height;
    const u64 color = GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0x00);

    for (int tz = 0; tz < TILES; tz++) {
        for (int tx = 0; tx < TILES; tx++) {
            for (int j = 0; j < SUB; j++) {
                for (int i = 0; i < SUB; i++) {
                    float x0 = -FLOOR_HALF + tx * TILE_M + i * s;
                    float z0 = -FLOOR_HALF + tz * TILE_M + j * s;
                    float x1 = x0 + s;
                    float z1 = z0 + s;

                    // Cada tile muestra la textura completa (0..tw, 0..th)
                    float u0 = i * tw / SUB,     u1 = (i + 1) * tw / SUB;
                    float v0 = j * th / SUB,     v1 = (j + 1) * th / SUB;

                    float ax, ay, bx, by, cx, cy, dx, dy;
                    if (!project(x0, z0, &ax, &ay)) continue;
                    if (!project(x1, z0, &bx, &by)) continue;
                    if (!project(x0, z1, &cx, &cy)) continue;
                    if (!project(x1, z1, &dx, &dy)) continue;

                    gsKit_prim_quad_texture(gsGlobal, &suelo,
                        ax, ay, u0, v0,
                        bx, by, u1, v0,
                        cx, cy, u0, v1,
                        dx, dy, u1, v1,
                        1.0f, color);
                }
            }
        }
    }
}

int main(void) {
    gsGlobal = gsKit_init_global();
    gsGlobal->ZBuffering = GS_SETTING_OFF;   // piso plano: no hace falta Z-buffer

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STD_OFF,
                D_CTRL_RCYC_OFF, D_CTRL_STD_OFF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);
    gsKit_init_screen(gsGlobal);

    loadModules();

    F = (gsGlobal->Width / 2.0f) / tanf(FOV_HALF_DEG * 3.14159265f / 180.0f);

    // gsKit_texture_png ya sube la textura a VRAM
    gsKit_texture_png(gsGlobal, &suelo, "host:suelo.png");
    suelo.Filter = GS_FILTER_LINEAR;

    while (1) {
        update();

        gsKit_clear(gsGlobal, GS_SETREG_RGBAQ(0x87, 0xCE, 0xEB, 0x00, 0x00));
        drawFloor();
        gsKit_queue_exec(gsGlobal);
        gsKit_sync_flip(gsGlobal);
    }

    return 0;
}
