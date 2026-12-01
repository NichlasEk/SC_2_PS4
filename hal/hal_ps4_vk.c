#include "recomp_hal.h"
#include "gpu.h"
#include "ps4_overlay.h"

#include <math.h>
#include <orbis/AudioOut.h>
#include <orbis/Pad.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HAL_TEXTURES 4096
#define MAX_AUDIO_BUFS   256

/* --------------------------------------------------------------------------
 * Graphics state (SceneGpu Vulkan/OpenGNM backend)
 * -------------------------------------------------------------------------- */
typedef struct Ps4TexSlot {
    int      used;
    int      uploaded;
    unsigned gpu_mat;
    int      w, h;
} Ps4TexSlot;

static SceneGpu  *g_gpu = NULL;
static Ps4TexSlot g_tex[MAX_HAL_TEXTURES];
static unsigned   g_deferred_free[MAX_HAL_TEXTURES];
static size_t     g_deferred_free_count = 0;

static int g_width = 640;
static int g_height = 480;
static int g_max_frames = 0;
static int g_frame_count = 0;
static int g_auto_demo = 0;
static uint32_t g_last_present_ms = 0;
static uint32_t g_last_poll_ms = 0;

/* D3D7 render state mirror */
static uint32_t g_bound_tex[2] = {0, 0};
static int      g_alpha_blend = 0;
static int      g_alpha_test = 0;
static int      g_colorkey_enable = 0;
static uint32_t g_alpha_ref = 0;
static uint32_t g_src_blend = 2;
static uint32_t g_dst_blend = 1;
static int      g_z_enable = 1;
static int      g_z_write = 1;

typedef struct DrawList {
    SceneVertex *verts;
    size_t       vcount;
    size_t       vcap;
    SceneBatch  *batches;
    size_t       bcount;
    size_t       bcap;
} DrawList;

static DrawList g_world = {0};
static DrawList g_overlay = {0};
static SceneVertex *g_submit_verts = NULL;
static size_t       g_submit_vcap = 0;
static SceneBatch  *g_submit_batches = NULL;
static size_t       g_submit_bcap = 0;

/* --------------------------------------------------------------------------
 * Input state (ScePad -> StarCraft Win32 virtual mouse + keyboard)
 * -------------------------------------------------------------------------- */
extern void recomp_post_win32_msg(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);

static int g_user_id = -1;
static int g_pad_handle = -1;
static uint32_t g_prev_buttons = 0;
static uint32_t g_prev_dir_mask = 0;
static uint32_t g_key_queue_vk[32];
static int      g_key_queue_dn[32];
static int      g_key_q_head = 0, g_key_q_tail = 0;

static float    g_cursor_x = 320.0f;
static float    g_cursor_y = 240.0f;
static int      g_mouse_x = 320;
static int      g_mouse_y = 240;
static uint32_t g_mouse_mk = 0;
static uint32_t g_last_lclick_ms = 0;
static uint8_t  g_vk_down[256];

void hal_get_mouse_pos(int *out_x, int *out_y) {
    if (out_x) *out_x = g_mouse_x;
    if (out_y) *out_y = g_mouse_y;
}

void hal_set_mouse_pos(int x, int y) {
    if (x < 0) x = 0;
    if (x >= g_width) x = g_width - 1;
    if (y < 0) y = 0;
    if (y >= g_height) y = g_height - 1;
    g_mouse_x = x;
    g_mouse_y = y;
    g_cursor_x = (float)x;
    g_cursor_y = (float)y;
}

int hal_get_vk_down(uint32_t vk) {
    return (vk < 256u) ? (g_vk_down[vk] != 0) : 0;
}

int hal_quit_requested(void) {
    return 0;
}

static void push_win32_key(uint32_t vk, int down) {
    if (vk < 256u) g_vk_down[vk] = down ? 1u : 0u;
    int next = (g_key_q_tail + 1) & 31;
    if (next != g_key_q_head) {
        g_key_queue_vk[g_key_q_tail] = vk;
        g_key_queue_dn[g_key_q_tail] = down;
        g_key_q_tail = next;
    }
    recomp_post_win32_msg(0, down ? 0x0100u : 0x0101u, vk, down ? 1u : 0xC0000001u);
}

int hal_pop_win32_key(uint32_t *out_vk, int *out_down, int remove) {
    if (g_key_q_head == g_key_q_tail) return 0;
    *out_vk = g_key_queue_vk[g_key_q_head];
    *out_down = g_key_queue_dn[g_key_q_head];
    if (remove) g_key_q_head = (g_key_q_head + 1) & 31;
    return 1;
}

uint32_t hal_get_time_ms(void) {
    if (g_auto_demo) {
        return 1000u + (uint32_t)g_frame_count * 50u;
    }
    return (uint32_t)(sceKernelGetProcessTime() / 1000ull);
}

/* --------------------------------------------------------------------------
 * Audio state (SceAudioOut 48 kHz S16 stereo software mixer)
 * -------------------------------------------------------------------------- */
typedef struct HalAudioBuf {
    int      used;
    uint8_t *pcm;
    uint32_t pcm_bytes;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t bits;
    double   play_pos;
    int      playing;
    int      loop;
    float    gain_l;
    float    gain_r;
    float    vol_linear;
    float    pan_norm;
} HalAudioBuf;

static HalAudioBuf       g_abufs[MAX_AUDIO_BUFS];
static int               g_audio_port = -1;
static OrbisPthread      g_audio_thread;
static OrbisPthreadMutex g_audio_mutex;
static int               g_audio_running = 0;
static int               g_audio_stop = 0;
static const uint32_t    g_out_rate = 48000u;

static void update_gains(HalAudioBuf *b) {
    float vl = b->vol_linear;
    float vr = b->vol_linear;
    if (b->pan_norm > 0.0f) vl *= (1.0f - b->pan_norm);
    if (b->pan_norm < 0.0f) vr *= (1.0f + b->pan_norm);
    b->gain_l = vl;
    b->gain_r = vr;
}

static void *ps4_audio_thread_fn(void *arg) {
    (void)arg;
    int16_t out[512 * 2];
    float mix[512 * 2];

    for (;;) {
        scePthreadMutexLock(&g_audio_mutex);
        if (g_audio_stop) {
            scePthreadMutexUnlock(&g_audio_mutex);
            break;
        }
        memset(mix, 0, sizeof(mix));
        for (int bi = 1; bi < MAX_AUDIO_BUFS; ++bi) {
            HalAudioBuf *b = &g_abufs[bi];
            if (!b->used || !b->playing || !b->pcm || b->pcm_bytes == 0) continue;
            uint32_t fb = (b->bits / 8u) * b->channels;
            if (fb == 0) continue;
            uint32_t total_frames = b->pcm_bytes / fb;
            if (total_frames == 0) continue;
            double step = (double)b->sample_rate / (double)g_out_rate;

            for (int i = 0; i < 512; ++i) {
                uint32_t idx = (uint32_t)b->play_pos;
                if (idx >= total_frames) {
                    if (b->loop) {
                        b->play_pos = fmod(b->play_pos, (double)total_frames);
                        idx = (uint32_t)b->play_pos;
                    } else {
                        b->playing = 0;
                        b->play_pos = 0.0;
                        break;
                    }
                }
                float sl = 0.0f, sr = 0.0f;
                const uint8_t *p = b->pcm + idx * fb;
                if (b->bits == 16) {
                    int16_t s0;
                    memcpy(&s0, p, 2);
                    sl = s0 / 32768.0f;
                    if (b->channels >= 2) {
                        int16_t s1;
                        memcpy(&s1, p + 2, 2);
                        sr = s1 / 32768.0f;
                    } else {
                        sr = sl;
                    }
                } else {
                    sl = ((int)p[0] - 128) / 128.0f;
                    sr = (b->channels >= 2) ? (((int)p[1] - 128) / 128.0f) : sl;
                }
                mix[i * 2 + 0] += sl * b->gain_l;
                mix[i * 2 + 1] += sr * b->gain_r;
                b->play_pos += step;
            }
        }
        scePthreadMutexUnlock(&g_audio_mutex);

        for (int i = 0; i < 512 * 2; ++i) {
            float v = mix[i] * 0.65f;
            if (v > 1.0f) v = 1.0f;
            if (v < -1.0f) v = -1.0f;
            out[i] = (int16_t)(v * 32767.0f);
        }
        if (sceAudioOutOutput(g_audio_port, out) < 0) break;
    }
    return NULL;
}

static void ps4_audio_init(void) {
    extern void ps4_trace(const char *msg);
    char msg[128];
    int rc = sceAudioOutInit();
    if (rc < 0 && (unsigned)rc != ORBIS_AUDIO_OUT_ERROR_ALREADY_INIT) {
        snprintf(msg, sizeof(msg), "  [audio-ERR] sceAudioOutInit=0x%x", rc);
        ps4_trace(msg);
        return;
    }
    g_audio_port = sceAudioOutOpen(0xFF, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, 512, 48000,
                                   ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    if (g_audio_port < 0 && g_user_id >= 0) {
        g_audio_port = sceAudioOutOpen(g_user_id, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, 512, 48000,
                                       ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    }
    if (g_audio_port < 0) {
        snprintf(msg, sizeof(msg), "  [audio-ERR] sceAudioOutOpen=0x%x", g_audio_port);
        ps4_trace(msg);
        return;
    }
    int32_t vols[2] = { 32768, 32768 };
    sceAudioOutSetVolume(g_audio_port, 3, vols);
    if (scePthreadMutexInit(&g_audio_mutex, NULL, "recomp_audio") != 0) {
        sceAudioOutClose(g_audio_port);
        g_audio_port = -1;
        return;
    }
    g_audio_stop = 0;
    if (scePthreadCreate(&g_audio_thread, NULL, ps4_audio_thread_fn, NULL, "recomp_audio") == 0) {
        g_audio_running = 1;
        snprintf(msg, sizeof(msg), "  [audio] OK port=%d (48kHz stereo, vol=0dB)", g_audio_port);
        ps4_trace(msg);
    }
}

/* --------------------------------------------------------------------------
 * Lifecycle
 * -------------------------------------------------------------------------- */
int hal_init(int width, int height, const char *title, int headless, const char *screenshot_path, int max_frames) {
    (void)title; (void)headless; (void)screenshot_path;
    g_width = width > 0 ? width : 854;
    g_height = height > 0 ? height : 480;
    g_max_frames = max_frames;
    g_auto_demo = (getenv("RECOMP_AUTO_START") != NULL);

    extern void ps4_trace(const char *msg);
    ps4_trace("  [hal] sceUserServiceInitialize");
    sceUserServiceInitialize(NULL);
    if (sceUserServiceGetInitialUser(&g_user_id) == 0) {
        ps4_trace("  [hal] scePadInit");
        if (scePadInit() == 0) {
            g_pad_handle = scePadOpen(g_user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
            if (g_pad_handle < 0) {
                g_pad_handle = scePadGetHandle(g_user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0);
            }
        }
        ps4_trace("  [hal] ps4_audio_init");
        ps4_audio_init();
    }

    ps4_trace("  [hal] scene_gpu_create");
    static const unsigned char white_px[4] = {255, 255, 255, 255};
    SceneTexture init_tex = { 1, 1, white_px, 0 };
    g_gpu = scene_gpu_create(131072, &init_tex, 1);
    if (!g_gpu) {
        ps4_trace("  [hal-ERR] scene_gpu_create failed");
        fprintf(stderr, "[hal-ps4] scene_gpu_create failed\n");
        return -1;
    }
    ps4_trace("  [hal] scene_gpu_create OK, hiding splash screen");
    sceSystemServiceHideSplashScreen();

    fprintf(stderr, "[hal-ps4] Vulkan/OpenGNM HAL initialized (game=%dx%d, pad=%d, audio=%d)\n",
            g_width, g_height, g_pad_handle, g_audio_port);
    return 0;
}

void hal_shutdown(void) {
    if (g_audio_running) {
        scePthreadMutexLock(&g_audio_mutex);
        g_audio_stop = 1;
        scePthreadMutexUnlock(&g_audio_mutex);
        scePthreadJoin(g_audio_thread, NULL);
        sceAudioOutOutput(g_audio_port, NULL);
        sceAudioOutClose(g_audio_port);
        scePthreadMutexDestroy(&g_audio_mutex);
        g_audio_running = 0;
        g_audio_port = -1;
    }
    if (g_pad_handle >= 0) {
        scePadClose(g_pad_handle);
        g_pad_handle = -1;
    }
    if (g_gpu) {
        scene_gpu_destroy(g_gpu);
        g_gpu = NULL;
    }
    free(g_world.verts); free(g_world.batches);
    free(g_overlay.verts); free(g_overlay.batches);
    free(g_submit_verts); free(g_submit_batches);
}

/* --------------------------------------------------------------------------
 * Input polling (DualShock 4 -> StarCraft Virtual Mouse + Hotkeys)
 * -------------------------------------------------------------------------- */
static void edge_vk_char(uint32_t prev, uint32_t curr, uint32_t mask, uint32_t vk, uint32_t ch) {
    int p = (prev & mask) != 0;
    int c = (curr & mask) != 0;
    if (c != p) {
        push_win32_key(vk, c);
        if (c && ch) recomp_post_win32_msg(0, 0x0102u, ch, 1u); /* WM_CHAR */
    }
}

static void pump_ovl_typed_text(void) {
    if (g_ovl_type_pos >= g_ovl_type_len) return;
    if (g_ovl_type_delay > 0) {
        g_ovl_type_delay--;
        return;
    }
    char c = g_ovl_type_buf[g_ovl_type_pos++];
    g_ovl_type_delay = 1;
    if (c == '\n') {
        recomp_post_win32_msg(0, 0x0100u, 0x0Du, 1u);
        recomp_post_win32_msg(0, 0x0102u, 0x0Du, 1u);
        recomp_post_win32_msg(0, 0x0101u, 0x0Du, 0xC0000001u);
    } else {
        uint32_t vk = (uint32_t)(unsigned char)c;
        if (c >= 'a' && c <= 'z') vk = (uint32_t)(c - 'a' + 'A');
        recomp_post_win32_msg(0, 0x0100u, vk, 1u);
        recomp_post_win32_msg(0, 0x0102u, (uint32_t)(unsigned char)c, 1u);
        recomp_post_win32_msg(0, 0x0101u, vk, 0xC0000001u);
    }
}

void hal_poll_input(HalInput *out) {
    if (out) memset(out, 0, sizeof(*out));

    uint32_t now = hal_get_time_ms();
    uint32_t dt_ms = (g_last_poll_ms > 0 && now >= g_last_poll_ms) ? (now - g_last_poll_ms) : 16u;
    if (dt_ms < 8u) return; /* Avoid over-polling on bursty Win32 PeekMessage loops */
    if (dt_ms > 50u) dt_ms = 50u;
    g_last_poll_ms = now;

    OrbisPadData pad;
    memset(&pad, 0, sizeof(pad));
    int ok = (g_pad_handle >= 0 && scePadReadState(g_pad_handle, &pad) >= 0 && pad.connected);
    uint32_t b = ok ? pad.buttons : 0u;

    ovl_handle_input(g_prev_buttons, b,
                     ORBIS_PAD_BUTTON_L3, ORBIS_PAD_BUTTON_R3,
                     ORBIS_PAD_BUTTON_UP, ORBIS_PAD_BUTTON_DOWN,
                     ORBIS_PAD_BUTTON_CROSS, ORBIS_PAD_BUTTON_CIRCLE);

    if (g_ovl_open) {
        g_prev_buttons = b;
        return;
    }

    pump_ovl_typed_text();

    /* Modifiers: R2 = Shift, L2 = Precision cursor / Ctrl for control group bind */
    int l2_held = ok && ((b & ORBIS_PAD_BUTTON_L2) || pad.analogButtons.l2 > 80);
    int r2_held = ok && ((b & ORBIS_PAD_BUTTON_R2) || pad.analogButtons.r2 > 80);
    uint32_t prev_r2 = (g_vk_down[0x10] != 0);
    if ((uint32_t)r2_held != prev_r2) {
        push_win32_key(0x10u, r2_held); /* VK_SHIFT */
    }
    if (r2_held) g_mouse_mk |= 0x0004u; else g_mouse_mk &= ~0x0004u;

    /* Left Stick -> Virtual Mouse Cursor (0..639, 0..479) */
    if (ok) {
        int lx = (int)pad.leftStick.x - 128;
        int ly = (int)pad.leftStick.y - 128;
        const int dead = 18;
        float fx = 0.0f, fy = 0.0f;
        if (abs(lx) > dead) {
            float n = (float)(abs(lx) - dead) / (float)(128 - dead);
            fx = (lx < 0 ? -1.0f : 1.0f) * (0.35f * n + 0.65f * n * n);
        }
        if (abs(ly) > dead) {
            float n = (float)(abs(ly) - dead) / (float)(128 - dead);
            fy = (ly < 0 ? -1.0f : 1.0f) * (0.35f * n + 0.65f * n * n);
        }
        if (fx != 0.0f || fy != 0.0f) {
            static const float speed_tbl[3] = { 0.65f, 1.00f, 1.45f };
            float spd = 8.0f * speed_tbl[g_ovl_cursor_speed % 3] * (l2_held ? 0.35f : 1.0f) * ((float)dt_ms / 16.67f);
            g_cursor_x += fx * spd;
            g_cursor_y += fy * spd;
            if (g_cursor_x < 0.0f) g_cursor_x = 0.0f;
            if (g_cursor_x > (float)(g_width - 1)) g_cursor_x = (float)(g_width - 1);
            if (g_cursor_y < 0.0f) g_cursor_y = 0.0f;
            if (g_cursor_y > (float)(g_height - 1)) g_cursor_y = (float)(g_height - 1);
            int nx = (int)(g_cursor_x + 0.5f);
            int ny = (int)(g_cursor_y + 0.5f);
            if (nx != g_mouse_x || ny != g_mouse_y) {
                g_mouse_x = nx;
                g_mouse_y = ny;
                uint32_t lp = ((uint32_t)(g_mouse_y & 0xFFFF) << 16) | (uint32_t)(g_mouse_x & 0xFFFF);
                recomp_post_win32_msg(0, 0x0200u, g_mouse_mk, lp); /* WM_MOUSEMOVE */
            }
        }
    }

    uint32_t lp = ((uint32_t)(g_mouse_y & 0xFFFF) << 16) | (uint32_t)(g_mouse_x & 0xFFFF);

    /* Cross -> Left Mouse Button (with double-tap -> WM_LBUTTONDBLCLK) */
    int prev_x = (g_prev_buttons & ORBIS_PAD_BUTTON_CROSS) != 0;
    int curr_x = (b & ORBIS_PAD_BUTTON_CROSS) != 0;
    if (curr_x != prev_x) {
        g_vk_down[0x01] = curr_x ? 1u : 0u; /* VK_LBUTTON */
        if (curr_x) g_mouse_mk |= 0x0001u; else g_mouse_mk &= ~0x0001u;
        uint32_t msg = curr_x ? 0x0201u : 0x0202u;
        if (curr_x && g_last_lclick_ms > 0 && (now - g_last_lclick_ms) < 320u) {
            msg = 0x0203u; /* WM_LBUTTONDBLCLK */
            g_last_lclick_ms = 0;
        } else if (curr_x) {
            g_last_lclick_ms = now;
        }
        recomp_post_win32_msg(0, msg, g_mouse_mk, lp);
    }

    /* Circle -> Right Mouse Button (Smart Move / Attack / Gather) */
    int prev_o = (g_prev_buttons & ORBIS_PAD_BUTTON_CIRCLE) != 0;
    int curr_o = (b & ORBIS_PAD_BUTTON_CIRCLE) != 0;
    if (curr_o != prev_o) {
        g_vk_down[0x02] = curr_o ? 1u : 0u; /* VK_RBUTTON */
        if (curr_o) g_mouse_mk |= 0x0002u; else g_mouse_mk &= ~0x0002u;
        recomp_post_win32_msg(0, curr_o ? 0x0204u : 0x0205u, g_mouse_mk, lp);
    }

    /* Right Stick + D-Pad -> Arrow Keys (Camera Pan) */
    uint32_t dir_mask = 0;
    if (ok) {
        int rx = (int)pad.rightStick.x - 128;
        int ry = (int)pad.rightStick.y - 128;
        if ((b & ORBIS_PAD_BUTTON_LEFT)  || rx < -45) dir_mask |= 1u;
        if ((b & ORBIS_PAD_BUTTON_UP)    || ry < -45) dir_mask |= 2u;
        if ((b & ORBIS_PAD_BUTTON_RIGHT) || rx >  45) dir_mask |= 4u;
        if ((b & ORBIS_PAD_BUTTON_DOWN)  || ry >  45) dir_mask |= 8u;
    }
    edge_vk_char(g_prev_dir_mask, dir_mask, 1u, 0x25u, 0); /* VK_LEFT */
    edge_vk_char(g_prev_dir_mask, dir_mask, 2u, 0x26u, 0); /* VK_UP */
    edge_vk_char(g_prev_dir_mask, dir_mask, 4u, 0x27u, 0); /* VK_RIGHT */
    edge_vk_char(g_prev_dir_mask, dir_mask, 8u, 0x28u, 0); /* VK_DOWN */
    g_prev_dir_mask = dir_mask;

    /* RTS Hotkeys */
    edge_vk_char(g_prev_buttons, b, ORBIS_PAD_BUTTON_SQUARE,    'A',  'a');  /* Attack-Move */
    edge_vk_char(g_prev_buttons, b, ORBIS_PAD_BUTTON_TRIANGLE,  'S',  's');  /* Stop / SCV */
    edge_vk_char(g_prev_buttons, b, ORBIS_PAD_BUTTON_OPTIONS,   0x1B, 0x1B); /* ESC: Menu / Skip */
    edge_vk_char(g_prev_buttons, b, ORBIS_PAD_BUTTON_TOUCH_PAD, 0x0D, 0x0D); /* ENTER: Confirm */

    /* L1 / R1 -> Control Groups 1 & 2 (hold L2 to bind with Ctrl+1 / Ctrl+2) */
    int prev_l1 = (g_prev_buttons & ORBIS_PAD_BUTTON_L1) != 0;
    int curr_l1 = (b & ORBIS_PAD_BUTTON_L1) != 0;
    if (curr_l1 != prev_l1) {
        if (curr_l1 && l2_held) push_win32_key(0x11u, 1); /* VK_CONTROL */
        push_win32_key('1', curr_l1);
        if (curr_l1) recomp_post_win32_msg(0, 0x0102u, '1', 1u);
        if (!curr_l1 && g_vk_down[0x11]) push_win32_key(0x11u, 0);
    }
    int prev_r1 = (g_prev_buttons & ORBIS_PAD_BUTTON_R1) != 0;
    int curr_r1 = (b & ORBIS_PAD_BUTTON_R1) != 0;
    if (curr_r1 != prev_r1) {
        if (curr_r1 && l2_held) push_win32_key(0x11u, 1); /* VK_CONTROL */
        push_win32_key('2', curr_r1);
        if (curr_r1) recomp_post_win32_msg(0, 0x0102u, '2', 1u);
        if (!curr_r1 && g_vk_down[0x11]) push_win32_key(0x11u, 0);
    }

    g_prev_buttons = b;
}

/* --------------------------------------------------------------------------
 * Textures
 * -------------------------------------------------------------------------- */
uint32_t hal_alloc_texture_id(void) {
    for (uint32_t i = 1; i < MAX_HAL_TEXTURES; ++i) {
        if (!g_tex[i].used) {
            memset(&g_tex[i], 0, sizeof(g_tex[i]));
            g_tex[i].used = 1;
            return i;
        }
    }
    return 0;
}

void hal_free_texture_id(uint32_t tex_id) {
    if (tex_id == 0 || tex_id >= MAX_HAL_TEXTURES) return;
    if (g_tex[tex_id].uploaded && g_tex[tex_id].gpu_mat > 0 && g_deferred_free_count < MAX_HAL_TEXTURES) {
        g_deferred_free[g_deferred_free_count++] = g_tex[tex_id].gpu_mat;
    }
    memset(&g_tex[tex_id], 0, sizeof(g_tex[tex_id]));
}

void hal_upload_texture(uint32_t tex_id, int width, int height, const uint8_t *rgba8) {
    if (!g_gpu || tex_id == 0 || tex_id >= MAX_HAL_TEXTURES || width <= 0 || height <= 0 || !rgba8) return;
    Ps4TexSlot *t = &g_tex[tex_id];
    if (t->uploaded && t->w == width && t->h == height && t->gpu_mat > 0) {
        scene_gpu_update_texture(g_gpu, t->gpu_mat, rgba8);
        return;
    }
    if (t->uploaded && t->gpu_mat > 0 && g_deferred_free_count < MAX_HAL_TEXTURES) {
        g_deferred_free[g_deferred_free_count++] = t->gpu_mat;
        t->uploaded = 0;
        t->gpu_mat = 0;
    }
    SceneTexture st = { (unsigned)width, (unsigned)height, rgba8, 0 };
    unsigned mat = 0;
    if (scene_gpu_add_textures(g_gpu, &st, 1, &mat) == 0) {
        t->uploaded = 1;
        t->gpu_mat = mat;
        t->w = width;
        t->h = height;
    }
}

/* --------------------------------------------------------------------------
 * Rendering
 * -------------------------------------------------------------------------- */
void hal_clear(uint32_t flags, uint32_t argb, float z) {
    (void)flags; (void)argb; (void)z;
}

void hal_set_viewport(int x, int y, int w, int h) {
    (void)x; (void)y;
    if (w > 0 && h > 0) {
        g_width = w;
        g_height = h;
    }
}

void hal_set_texture(int stage, uint32_t tex_id) {
    if (stage < 0 || stage >= 2) return;
    g_bound_tex[stage] = tex_id;
}

void hal_set_render_state(uint32_t state, uint32_t value) {
    switch (state) {
        case 7:  g_z_enable = (value != 0); break;
        case 14: g_z_write = (value != 0); break;
        case 15: g_alpha_test = (value != 0); break;
        case 19: g_src_blend = value; break;
        case 20: g_dst_blend = value; break;
        case 24: g_alpha_ref = value & 0xFFu; break;
        case 27: g_alpha_blend = (value != 0); break;
        case 41: g_colorkey_enable = (value != 0); break;
        default: break;
    }
}

void hal_set_texture_stage_state(int stage, uint32_t type, uint32_t value) {
    (void)stage; (void)type; (void)value;
}

static SceneVertex to_scene_vertex(const HalVertex *v) {
    SceneVertex sv;
    float w = (v->rhw > 1e-6f && v->rhw < 1e6f) ? (1.0f / v->rhw) : 1.0f;
    float nx = (v->x / (float)g_width) * 2.0f - 1.0f;
    if (g_ovl_aspect_43) nx *= 0.75f;
    float ny = (v->y / (float)g_height) * 2.0f - 1.0f;
    float nz = v->z;
    if (nz < 0.0f) nz = 0.0f;
    if (nz > 1.0f) nz = 1.0f;

    sv.position[0] = nx * w;
    sv.position[1] = ny * w;
    sv.position[2] = nz * w;
    sv.position[3] = w;
    sv.uv[0] = v->u;
    sv.uv[1] = v->v;

    float a = g_alpha_blend ? (((v->diffuse >> 24) & 0xFFu) / 255.0f) : 1.0f;
    float r = ((v->diffuse >> 16) & 0xFFu) / 255.0f;
    float g = ((v->diffuse >> 8) & 0xFFu) / 255.0f;
    float b = (v->diffuse & 0xFFu) / 255.0f;
    if (g_alpha_blend && g_dst_blend == 2u) { /* additive: premultiply by alpha */
        r *= a; g *= a; b *= a;
    }
    sv.color[0] = r;
    sv.color[1] = g;
    sv.color[2] = b;
    /* flags passed via offset: x = vertex alpha, y = alpha-test threshold (-1.0 = disabled) */
    float thresh = -1.0f;
    if (g_alpha_test || g_colorkey_enable) {
        thresh = g_alpha_test ? ((float)g_alpha_ref / 255.0f) : 0.01f;
        if (thresh < 0.01f) thresh = 0.01f;
    }
    sv.offset[0] = a;
    sv.offset[1] = thresh;
    sv.offset[2] = 0.0f;
    return sv;
}

static int reserve_list(DrawList *dl, size_t add_v) {
    if (dl->vcount + add_v > dl->vcap) {
        size_t nc = dl->vcap ? dl->vcap * 2u : 16384u;
        while (nc < dl->vcount + add_v) nc *= 2u;
        SceneVertex *nv = (SceneVertex *)realloc(dl->verts, nc * sizeof(*nv));
        if (!nv) return -1;
        dl->verts = nv;
        dl->vcap = nc;
    }
    if (dl->bcount + 1u > dl->bcap) {
        size_t nc = dl->bcap ? dl->bcap * 2u : 1024u;
        SceneBatch *nb = (SceneBatch *)realloc(dl->batches, nc * sizeof(*nb));
        if (!nb) return -1;
        dl->batches = nb;
        dl->bcap = nc;
    }
    return 0;
}

static void push_tri(DrawList *dl, const HalVertex *a, const HalVertex *b, const HalVertex *c) {
    dl->verts[dl->vcount++] = to_scene_vertex(a);
    dl->verts[dl->vcount++] = to_scene_vertex(b);
    dl->verts[dl->vcount++] = to_scene_vertex(c);
}

void hal_draw_tlverts(uint32_t prim_type, const HalVertex *verts, uint32_t vcount,
                      const uint16_t *indices, uint32_t icount) {
    if (!g_gpu || !verts || vcount < 3) return;
    uint32_t n = (indices && icount > 0) ? icount : vcount;
    size_t max_tris = 0;
    if (prim_type == 4u) max_tris = n / 3u;
    else if (prim_type == 5u || prim_type == 6u) max_tris = (n >= 3u) ? (n - 2u) : 0u;
    else return;
    if (max_tris == 0) return;

    DrawList *dl = &g_world;
    if (reserve_list(dl, max_tris * 3u) != 0) return;

    unsigned mat = 0;
    uint32_t tid = g_bound_tex[0];
    if (tid > 0 && tid < MAX_HAL_TEXTURES && g_tex[tid].uploaded) {
        mat = g_tex[tid].gpu_mat;
    }
    unsigned blend = 0;
    if (!g_z_enable) {
        if (!g_alpha_blend) blend = 4u;            /* Overlay Opaque */
        else if (g_dst_blend == 2u) blend = 6u;    /* Overlay Additive */
        else blend = 5u;                           /* Overlay Alpha-blend */
    } else {
        if (!g_alpha_blend) blend = 0u;            /* Opaque */
        else if (g_dst_blend == 2u) blend = 2u;    /* Additive */
        else if (g_src_blend == 9u && g_dst_blend == 1u) blend = 3u; /* Multiplicative */
        else blend = 1u;                           /* Alpha-blend */
    }

    size_t first = dl->vcount;
    if (prim_type == 4u) {
        for (uint32_t i = 0; i + 2u < n; i += 3u) {
            uint32_t i0 = indices ? indices[i + 0u] : (i + 0u);
            uint32_t i1 = indices ? indices[i + 1u] : (i + 1u);
            uint32_t i2 = indices ? indices[i + 2u] : (i + 2u);
            if (i0 < vcount && i1 < vcount && i2 < vcount) {
                push_tri(dl, &verts[i0], &verts[i1], &verts[i2]);
            }
        }
    } else if (prim_type == 5u) {
        for (uint32_t i = 0; i + 2u < n; ++i) {
            uint32_t i0 = indices ? indices[i + 0u] : (i + 0u);
            uint32_t i1 = indices ? indices[i + 1u] : (i + 1u);
            uint32_t i2 = indices ? indices[i + 2u] : (i + 2u);
            if (i0 < vcount && i1 < vcount && i2 < vcount) {
                if (i & 1u) push_tri(dl, &verts[i1], &verts[i0], &verts[i2]);
                else        push_tri(dl, &verts[i0], &verts[i1], &verts[i2]);
            }
        }
    } else if (prim_type == 6u) {
        uint32_t i0 = indices ? indices[0] : 0u;
        for (uint32_t i = 1u; i + 1u < n; ++i) {
            uint32_t i1 = indices ? indices[i] : i;
            uint32_t i2 = indices ? indices[i + 1u] : (i + 1u);
            if (i0 < vcount && i1 < vcount && i2 < vcount) {
                push_tri(dl, &verts[i0], &verts[i1], &verts[i2]);
            }
        }
    }

    size_t added = dl->vcount - first;
    if (added == 0) return;

    /* Coalesce with previous batch if same texture & blend */
    if (dl->bcount > 0) {
        SceneBatch *prev = &dl->batches[dl->bcount - 1u];
        if (prev->texture == mat && prev->blend == blend && prev->first + prev->count == first) {
            prev->count += (unsigned)added;
            return;
        }
    }
    dl->batches[dl->bcount++] = (SceneBatch){ (unsigned)first, (unsigned)added, mat, blend };
}

void hal_draw_backbuffer_2d(uint32_t tex_id) {
    if (!g_gpu || g_world.vcount > 0 || g_overlay.vcount > 0) return;
    if (tex_id == 0 || tex_id >= MAX_HAL_TEXTURES || !g_tex[tex_id].uploaded) return;
    HalVertex q[4] = {
        { 0.0f,           0.0f,            0.5f, 1.0f, 0xFFFFFFFFu, 0xFFFFFFFFu, 0.0f, 0.0f, 0.0f, 0.0f },
        { (float)g_width, 0.0f,            0.5f, 1.0f, 0xFFFFFFFFu, 0xFFFFFFFFu, 1.0f, 0.0f, 0.0f, 0.0f },
        { (float)g_width, (float)g_height, 0.5f, 1.0f, 0xFFFFFFFFu, 0xFFFFFFFFu, 1.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f,           (float)g_height, 0.5f, 1.0f, 0xFFFFFFFFu, 0xFFFFFFFFu, 0.0f, 1.0f, 0.0f, 0.0f },
    };
    int old_z = g_z_enable;
    uint32_t old_t = g_bound_tex[0];
    g_z_enable = 0;
    g_bound_tex[0] = tex_id;
    hal_draw_tlverts(6u, q, 4, NULL, 0);
    g_z_enable = old_z;
    g_bound_tex[0] = old_t;
}

static void ovl_push_rect(float x0, float y0, float x1, float y1, float r, float g, float b, float a) {
    DrawList *dl = &g_overlay;
    if (reserve_list(dl, 6u) != 0) return;
    size_t first = dl->vcount;
    SceneVertex v[4];
    float xs[4] = { x0, x1, x1, x0 };
    float ys[4] = { y0, y0, y1, y1 };
    for (int i = 0; i < 4; ++i) {
        v[i].position[0] = xs[i];
        v[i].position[1] = ys[i];
        v[i].position[2] = 0.0f;
        v[i].position[3] = 1.0f;
        v[i].uv[0] = 0.0f;
        v[i].uv[1] = 0.0f;
        v[i].color[0] = r;
        v[i].color[1] = g;
        v[i].color[2] = b;
        v[i].offset[0] = a;
        v[i].offset[1] = -1.0f;
        v[i].offset[2] = 0.0f;
    }
    dl->verts[dl->vcount++] = v[0];
    dl->verts[dl->vcount++] = v[1];
    dl->verts[dl->vcount++] = v[2];
    dl->verts[dl->vcount++] = v[0];
    dl->verts[dl->vcount++] = v[2];
    dl->verts[dl->vcount++] = v[3];

    if (dl->bcount > 0) {
        SceneBatch *prev = &dl->batches[dl->bcount - 1u];
        if (prev->texture == 0u && prev->blend == 5u && prev->first + prev->count == first) {
            prev->count += 6u;
            return;
        }
    }
    dl->batches[dl->bcount++] = (SceneBatch){ (unsigned)first, 6u, 0u, 5u };
}

int hal_present(void) {
    if (!g_gpu) return 0;

    /* StarCraft calls IDirectDrawSurface::Unlock() multiple times per game tick.
     * Throttle PS4 VSync presents to ~60Hz so dirty-rect unlocks don't stall! */
    uint32_t now = hal_get_time_ms();
    if (g_frame_count > 0 && (now - g_last_present_ms) < 14u) {
        g_world.vcount = 0;
        g_world.bcount = 0;
        g_overlay.vcount = 0;
        g_overlay.bcount = 0;
        return 0;
    }
    g_last_present_ms = now;

    g_frame_count++;
    if (g_frame_count == 1) {
        extern void ps4_trace(const char *msg);
        ps4_trace("[8] first hal_present() submitting frame");
    }

    ovl_render_menu(ovl_push_rect);

    size_t total_v = g_world.vcount + g_overlay.vcount;
    size_t total_b = g_world.bcount + g_overlay.bcount;
    if (total_v > g_submit_vcap) {
        g_submit_vcap = total_v + 4096u;
        g_submit_verts = (SceneVertex *)realloc(g_submit_verts, g_submit_vcap * sizeof(SceneVertex));
    }
    if (total_b > g_submit_bcap) {
        g_submit_bcap = total_b + 256u;
        g_submit_batches = (SceneBatch *)realloc(g_submit_batches, g_submit_bcap * sizeof(SceneBatch));
    }

    if (total_v > 0 && g_submit_verts && g_submit_batches) {
        if (g_world.vcount > 0) {
            memcpy(g_submit_verts, g_world.verts, g_world.vcount * sizeof(SceneVertex));
            memcpy(g_submit_batches, g_world.batches, g_world.bcount * sizeof(SceneBatch));
        }
        if (g_overlay.vcount > 0) {
            memcpy(g_submit_verts + g_world.vcount, g_overlay.verts, g_overlay.vcount * sizeof(SceneVertex));
            for (size_t i = 0; i < g_overlay.bcount; ++i) {
                SceneBatch b = g_overlay.batches[i];
                b.first += (unsigned)g_world.vcount;
                g_submit_batches[g_world.bcount + i] = b;
            }
        }
        scene_gpu_draw(g_gpu, g_submit_verts, total_v, g_submit_batches, total_b, g_world.bcount);
    } else {
        /* Empty frame: still present a cleared swapchain image */
        SceneVertex dummy = { {0, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 100, 0} };
        scene_gpu_draw(g_gpu, &dummy, 0, NULL, 0, 0);
    }

    /* Release any textures freed during the completed frame */
    for (size_t i = 0; i < g_deferred_free_count; ++i) {
        scene_gpu_release_textures(g_gpu, g_deferred_free[i], 1);
    }
    g_deferred_free_count = 0;

    g_world.vcount = 0;
    g_world.bcount = 0;
    g_overlay.vcount = 0;
    g_overlay.bcount = 0;

    hal_poll_input(NULL);
    if (g_max_frames > 0 && g_frame_count >= g_max_frames) return 1;
    return 0;
}

/* --------------------------------------------------------------------------
 * Audio API
 * -------------------------------------------------------------------------- */
uint32_t hal_audio_create_buffer(uint32_t sample_rate, uint32_t channels, uint32_t bits_per_sample) {
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    uint32_t id = 0;
    for (uint32_t i = 1; i < MAX_AUDIO_BUFS; ++i) {
        if (!g_abufs[i].used) {
            HalAudioBuf *b = &g_abufs[i];
            memset(b, 0, sizeof(*b));
            b->used = 1;
            b->sample_rate = sample_rate ? sample_rate : 22050u;
            b->channels = (channels == 2u) ? 2u : 1u;
            b->bits = (bits_per_sample == 8u) ? 8u : 16u;
            b->vol_linear = 1.0f;
            b->pan_norm = 0.0f;
            update_gains(b);
            id = i;
            break;
        }
    }
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
    return id;
}

void hal_audio_upload_pcm(uint32_t buf_id, const uint8_t *data, uint32_t bytes) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS || !data || bytes == 0) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        uint8_t *copy = (uint8_t *)realloc(b->pcm, bytes);
        if (copy) {
            memcpy(copy, data, bytes);
            b->pcm = copy;
            b->pcm_bytes = bytes;
        }
    }
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}

void hal_audio_play(uint32_t buf_id, int loop) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        b->loop = loop ? 1 : 0;
        b->playing = 1;
    }
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}

void hal_audio_stop(uint32_t buf_id) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) b->playing = 0;
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}

void hal_audio_set_volume(uint32_t buf_id, int32_t dsound_mb) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        if (dsound_mb <= -10000) b->vol_linear = 0.0f;
        else if (dsound_mb >= 0) b->vol_linear = 1.0f;
        else b->vol_linear = powf(10.0f, (float)dsound_mb / 2000.0f);
        update_gains(b);
    }
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}

void hal_audio_set_volume_linear(uint32_t buf_id, float vol) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        if (vol < 0.0f) vol = 0.0f;
        if (vol > 1.0f) vol = 1.0f;
        b->vol_linear = vol;
        update_gains(b);
    }
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}

void hal_audio_set_pan(uint32_t buf_id, int32_t dsound_pan) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        float p = (float)dsound_pan / 10000.0f;
        if (p < -1.0f) p = -1.0f;
        if (p > 1.0f) p = 1.0f;
        b->pan_norm = p;
        update_gains(b);
    }
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}

void hal_audio_set_frequency(uint32_t buf_id, uint32_t hz) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS || hz < 100u || hz > 192000u) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) b->sample_rate = hz;
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}

void hal_audio_set_play_pos(uint32_t buf_id, uint32_t byte_pos) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        uint32_t fb = (b->bits / 8u) * b->channels;
        if (fb > 0) b->play_pos = (double)(byte_pos / fb);
    }
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}

int hal_audio_is_playing(uint32_t buf_id) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return 0;
    return g_abufs[buf_id].used ? g_abufs[buf_id].playing : 0;
}

uint32_t hal_audio_get_play_pos(uint32_t buf_id) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return 0;
    HalAudioBuf *b = &g_abufs[buf_id];
    if (!b->used) return 0;
    uint32_t fb = (b->bits / 8u) * b->channels;
    return (uint32_t)b->play_pos * fb;
}

void hal_audio_destroy_buffer(uint32_t buf_id) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_running) scePthreadMutexLock(&g_audio_mutex);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        free(b->pcm);
        memset(b, 0, sizeof(*b));
    }
    if (g_audio_running) scePthreadMutexUnlock(&g_audio_mutex);
}
