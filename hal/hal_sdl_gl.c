#define GL_GLEXT_PROTOTYPES
#include "recomp_hal.h"

#include <SDL2/SDL.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HAL_TEXTURES 8192
#define MAX_AUDIO_BUFS   256

static SDL_Window   *g_win = NULL;
static SDL_GLContext g_ctx = NULL;
static int g_width = 640;     /* Logical game resolution */
static int g_height = 480;
static int g_win_w = 1024;    /* Actual drawable window size */
static int g_win_h = 768;
static int g_fullscreen = 0;
static int g_headless = 0;
static char g_screenshot_path[512] = "";
static int g_max_frames = 0;
static int g_frame_count = 0;
static int g_quit = 0;
static int g_auto_demo = 0;
static uint32_t g_key_queue_vk[32];
static int      g_key_queue_dn[32];
static int      g_key_q_head = 0, g_key_q_tail = 0;

static void push_win32_key(uint32_t vk, int down) {
    int next = (g_key_q_tail + 1) & 31;
    if (next != g_key_q_head) {
        g_key_queue_vk[g_key_q_tail] = vk;
        g_key_queue_dn[g_key_q_tail] = down;
        g_key_q_tail = next;
    }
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
    return SDL_GetTicks();
}

static GLuint g_gl_tex[MAX_HAL_TEXTURES];
static uint8_t g_tex_used[MAX_HAL_TEXTURES];
static uint32_t g_bound_tex[2] = {0, 0};

/* D3D7 render state mirror */
static int g_alpha_blend = 0;
static int g_alpha_test = 0;
static int g_colorkey_enable = 0;
static uint32_t g_alpha_ref = 0;
static uint32_t g_alpha_func = 8; /* D3DCMP_ALWAYS */
static uint32_t g_src_blend = 2; /* D3DBLEND_ONE */
static uint32_t g_dst_blend = 1; /* D3DBLEND_ZERO */
static int g_z_enable = 1;
static int g_z_write = 1;
static int g_fog_enable = 0;
static uint32_t g_fog_color = 0;
static uint32_t g_fog_table_mode = 0;
static float g_fog_start = 0.0f;
static float g_fog_end = 1.0f;
static uint32_t g_tex_addr_u[2] = {1, 1}; /* D3DTADDRESS_WRAP */
static uint32_t g_tex_addr_v[2] = {1, 1};
static uint32_t g_tex_color_op[2] = {4, 1}; /* stage0=MODULATE, stage1=DISABLE */
static int g_frame_had_3d = 0;

static GLenum d3d_blend_to_gl(uint32_t b) {
    switch (b) {
        case 1: return GL_ZERO;
        case 2: return GL_ONE;
        case 3: return GL_SRC_COLOR;
        case 4: return GL_ONE_MINUS_SRC_COLOR;
        case 5: return GL_SRC_ALPHA;
        case 6: return GL_ONE_MINUS_SRC_ALPHA;
        case 7: return GL_DST_ALPHA;
        case 8: return GL_ONE_MINUS_DST_ALPHA;
        case 9: return GL_DST_COLOR;
        case 10: return GL_ONE_MINUS_DST_COLOR;
        default: return GL_ONE;
    }
}

int hal_init(int width, int height, const char *title, int headless, const char *screenshot_path, int max_frames) {
    g_width = width > 0 ? width : 640;
    g_height = height > 0 ? height : 480;
    g_headless = headless;
    g_max_frames = max_frames;
    g_auto_demo = (getenv("RECOMP_AUTO_START") != NULL);
    if (screenshot_path && screenshot_path[0]) {
        snprintf(g_screenshot_path, sizeof(g_screenshot_path), "%s", screenshot_path);
    }

    if (SDL_Init(SDL_INIT_VIDEO | (headless ? 0u : SDL_INIT_AUDIO)) != 0) {
        fprintf(stderr, "[hal] SDL_Init failed: %s\n", SDL_GetError());
        return -1;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

    g_win_w = headless ? g_width : 1024;
    g_win_h = headless ? g_height : 768;
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | (headless ? SDL_WINDOW_HIDDEN : SDL_WINDOW_SHOWN);
    g_win = SDL_CreateWindow(title ? title : "Messiah (Recomp)",
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             g_win_w, g_win_h, flags);
    if (!g_win) {
        fprintf(stderr, "[hal] SDL_CreateWindow failed: %s\n", SDL_GetError());
        return -1;
    }
    if (!headless) SDL_ShowCursor(SDL_DISABLE);
    g_ctx = SDL_GL_CreateContext(g_win);
    if (!g_ctx) {
        fprintf(stderr, "[hal] SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        return -1;
    }
    SDL_GL_SetSwapInterval(headless ? 0 : 1);

    glViewport(0, 0, g_win_w, g_win_h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, (double)g_width, (double)g_height, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_CULL_FACE);
    glDisable(GL_LIGHTING);
    glShadeModel(GL_SMOOTH);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    if (!headless) {
        extern void hal_audio_open_sdl(void);
        hal_audio_open_sdl();
    }

    fprintf(stderr, "[hal] SDL2+OpenGL initialized (game=%dx%d, win=%dx%d, headless=%d, GL=%s)\n",
            g_width, g_height, g_win_w, g_win_h, headless, (const char *)glGetString(GL_RENDERER));
    return 0;
}

void hal_shutdown(void) {
    if (g_ctx) { SDL_GL_DeleteContext(g_ctx); g_ctx = NULL; }
    if (g_win) { SDL_DestroyWindow(g_win); g_win = NULL; }
    SDL_Quit();
}

/* Map SDL scancodes to DirectInput DIK_* codes */
extern void recomp_post_win32_msg(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
static int g_mouse_x = 320;
static int g_mouse_y = 240;
static uint32_t g_mouse_mk = 0;
static uint8_t g_vk_down[256];

void hal_get_mouse_pos(int *out_x, int *out_y) {
    if (out_x) *out_x = g_mouse_x;
    if (out_y) *out_y = g_mouse_y;
}
void hal_set_mouse_pos(int x, int y) {
    if (x < 0) x = 0; if (x >= g_width) x = g_width - 1;
    if (y < 0) y = 0; if (y >= g_height) y = g_height - 1;
    g_mouse_x = x;
    g_mouse_y = y;
}
int hal_get_vk_down(uint32_t vk) {
    return (vk < 256u) ? (int)g_vk_down[vk] : 0;
}
int hal_quit_requested(void) {
    return g_quit;
}

static uint8_t sdl_to_dik(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_ESCAPE: return 0x01;
        case SDL_SCANCODE_1: return 0x02; case SDL_SCANCODE_2: return 0x03;
        case SDL_SCANCODE_3: return 0x04; case SDL_SCANCODE_4: return 0x05;
        case SDL_SCANCODE_5: return 0x06; case SDL_SCANCODE_6: return 0x07;
        case SDL_SCANCODE_7: return 0x08; case SDL_SCANCODE_8: return 0x09;
        case SDL_SCANCODE_9: return 0x0A; case SDL_SCANCODE_0: return 0x0B;
        case SDL_SCANCODE_BACKSPACE: return 0x0E;
        case SDL_SCANCODE_TAB: return 0x0F;
        case SDL_SCANCODE_Q: return 0x10; case SDL_SCANCODE_W: return 0x11;
        case SDL_SCANCODE_E: return 0x12; case SDL_SCANCODE_R: return 0x13;
        case SDL_SCANCODE_T: return 0x14; case SDL_SCANCODE_Y: return 0x15;
        case SDL_SCANCODE_U: return 0x16; case SDL_SCANCODE_I: return 0x17;
        case SDL_SCANCODE_O: return 0x18; case SDL_SCANCODE_P: return 0x19;
        case SDL_SCANCODE_RETURN: return 0x1C;
        case SDL_SCANCODE_LCTRL: return 0x1D;
        case SDL_SCANCODE_A: return 0x1E; case SDL_SCANCODE_S: return 0x1F;
        case SDL_SCANCODE_D: return 0x20; case SDL_SCANCODE_F: return 0x21;
        case SDL_SCANCODE_G: return 0x22; case SDL_SCANCODE_H: return 0x23;
        case SDL_SCANCODE_J: return 0x24; case SDL_SCANCODE_K: return 0x25;
        case SDL_SCANCODE_L: return 0x26;
        case SDL_SCANCODE_LSHIFT: return 0x2A;
        case SDL_SCANCODE_Z: return 0x2C; case SDL_SCANCODE_X: return 0x2D;
        case SDL_SCANCODE_C: return 0x2E; case SDL_SCANCODE_V: return 0x2F;
        case SDL_SCANCODE_B: return 0x30; case SDL_SCANCODE_N: return 0x31;
        case SDL_SCANCODE_M: return 0x32;
        case SDL_SCANCODE_RSHIFT: return 0x36;
        case SDL_SCANCODE_LALT: return 0x38;
        case SDL_SCANCODE_SPACE: return 0x39;
        case SDL_SCANCODE_F1: return 0x3B; case SDL_SCANCODE_F2: return 0x3C;
        case SDL_SCANCODE_F3: return 0x3D; case SDL_SCANCODE_F4: return 0x3E;
        case SDL_SCANCODE_F5: return 0x3F; case SDL_SCANCODE_F6: return 0x40;
        case SDL_SCANCODE_F7: return 0x41; case SDL_SCANCODE_F8: return 0x42;
        case SDL_SCANCODE_F9: return 0x43; case SDL_SCANCODE_F10: return 0x44;
        case SDL_SCANCODE_F11: return 0x57; case SDL_SCANCODE_F12: return 0x58;
        case SDL_SCANCODE_MINUS: return 0x0C; case SDL_SCANCODE_EQUALS: return 0x0D;
        case SDL_SCANCODE_LEFTBRACKET: return 0x1A; case SDL_SCANCODE_RIGHTBRACKET: return 0x1B;
        case SDL_SCANCODE_SEMICOLON: return 0x27; case SDL_SCANCODE_APOSTROPHE: return 0x28;
        case SDL_SCANCODE_GRAVE: return 0x29; case SDL_SCANCODE_BACKSLASH: return 0x2B;
        case SDL_SCANCODE_COMMA: return 0x33; case SDL_SCANCODE_PERIOD: return 0x34;
        case SDL_SCANCODE_SLASH: return 0x35;
        case SDL_SCANCODE_RCTRL: return 0x9D; case SDL_SCANCODE_RALT: return 0xB8;
        case SDL_SCANCODE_KP_ENTER: return 0x9C;
        case SDL_SCANCODE_KP_0: return 0x52; case SDL_SCANCODE_KP_1: return 0x4F;
        case SDL_SCANCODE_KP_2: return 0x50; case SDL_SCANCODE_KP_3: return 0x51;
        case SDL_SCANCODE_KP_4: return 0x4B; case SDL_SCANCODE_KP_5: return 0x4C;
        case SDL_SCANCODE_KP_6: return 0x4D; case SDL_SCANCODE_KP_7: return 0x47;
        case SDL_SCANCODE_KP_8: return 0x48; case SDL_SCANCODE_KP_9: return 0x49;
        case SDL_SCANCODE_HOME: return 0xC7; case SDL_SCANCODE_UP: return 0xC8;
        case SDL_SCANCODE_PAGEUP: return 0xC9; case SDL_SCANCODE_LEFT: return 0xCB;
        case SDL_SCANCODE_RIGHT: return 0xCD; case SDL_SCANCODE_END: return 0xCF;
        case SDL_SCANCODE_DOWN: return 0xD0; case SDL_SCANCODE_PAGEDOWN: return 0xD1;
        case SDL_SCANCODE_INSERT: return 0xD2; case SDL_SCANCODE_DELETE: return 0xD3;
        case SDL_SCANCODE_PAUSE: return 0xC5;
        case SDL_SCANCODE_KP_MULTIPLY: return 0x37;
        case SDL_SCANCODE_KP_MINUS: return 0x4A;
        case SDL_SCANCODE_KP_PLUS: return 0x4E;
        default: return 0;
    }
}

static int g_mouse_dx_acc = 0;
static int g_mouse_dy_acc = 0;

void hal_poll_input(HalInput *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!g_win) return;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) g_quit = 1;
        if (ev.type == SDL_WINDOWEVENT &&
            (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || ev.window.event == SDL_WINDOWEVENT_RESIZED)) {
            SDL_GL_GetDrawableSize(g_win, &g_win_w, &g_win_h);
            glViewport(0, 0, g_win_w, g_win_h);
        }
        if (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode == SDL_SCANCODE_F11) {
            g_fullscreen = !g_fullscreen;
            SDL_SetWindowFullscreen(g_win, g_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
            SDL_GL_GetDrawableSize(g_win, &g_win_w, &g_win_h);
            glViewport(0, 0, g_win_w, g_win_h);
        }
        if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
            uint32_t vk = 0;
            SDL_Scancode sc = ev.key.keysym.scancode;
            if (sc == SDL_SCANCODE_ESCAPE) vk = 0x1B;
            else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) vk = 0x0D;
            else if (sc == SDL_SCANCODE_SPACE) vk = 0x20;
            else if (sc == SDL_SCANCODE_BACKSPACE) vk = 0x08;
            else if (sc == SDL_SCANCODE_TAB) vk = 0x09;
            else if (sc == SDL_SCANCODE_PAUSE) vk = 0x13;
            else if (sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT) vk = 0x10;
            else if (sc == SDL_SCANCODE_LCTRL || sc == SDL_SCANCODE_RCTRL) vk = 0x11;
            else if (sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT) vk = 0x12;
            else if (sc == SDL_SCANCODE_UP) vk = 0x26;
            else if (sc == SDL_SCANCODE_DOWN) vk = 0x28;
            else if (sc == SDL_SCANCODE_LEFT) vk = 0x25;
            else if (sc == SDL_SCANCODE_RIGHT) vk = 0x27;
            else if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) vk = 'A' + (sc - SDL_SCANCODE_A);
            else if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) vk = '1' + (sc - SDL_SCANCODE_1);
            else if (sc == SDL_SCANCODE_0) vk = '0';
            else if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) vk = 0x70 + (sc - SDL_SCANCODE_F1);
            if (vk) {
                g_vk_down[vk & 0xFFu] = (ev.type == SDL_KEYDOWN) ? 1u : 0u;
                push_win32_key(vk, ev.type == SDL_KEYDOWN);
                if (ev.type == SDL_KEYDOWN) {
                    if (vk == 0x08 || vk == 0x0D || vk == 0x1B || vk == 0x20 || (vk >= '0' && vk <= '9')) {
                        recomp_post_win32_msg(0, 0x0102u, vk, 1u); /* WM_CHAR */
                    } else if (vk >= 'A' && vk <= 'Z') {
                        uint32_t ch = (g_vk_down[0x10] ? vk : (vk + 32u));
                        recomp_post_win32_msg(0, 0x0102u, ch, 1u); /* WM_CHAR */
                    }
                }
            }
        }
        if (ev.type == SDL_MOUSEMOTION) {
            g_mouse_dx_acc += ev.motion.xrel;
            g_mouse_dy_acc += ev.motion.yrel;
            int mx = (g_win_w > 0) ? (ev.motion.x * g_width / g_win_w) : ev.motion.x;
            int my = (g_win_h > 0) ? (ev.motion.y * g_height / g_win_h) : ev.motion.y;
            if (mx < 0) mx = 0; if (mx >= g_width) mx = g_width - 1;
            if (my < 0) my = 0; if (my >= g_height) my = g_height - 1;
            g_mouse_x = mx;
            g_mouse_y = my;
            uint32_t lp = ((uint32_t)(uint16_t)my << 16) | (uint32_t)(uint16_t)mx;
            recomp_post_win32_msg(0, 0x0200u, g_mouse_mk, lp); /* WM_MOUSEMOVE */
        }
        if (ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP) {
            int down = (ev.type == SDL_MOUSEBUTTONDOWN);
            int mx = (g_win_w > 0) ? (ev.button.x * g_width / g_win_w) : ev.button.x;
            int my = (g_win_h > 0) ? (ev.button.y * g_height / g_win_h) : ev.button.y;
            if (mx < 0) mx = 0; if (mx >= g_width) mx = g_width - 1;
            if (my < 0) my = 0; if (my >= g_height) my = g_height - 1;
            g_mouse_x = mx;
            g_mouse_y = my;
            uint32_t lp = ((uint32_t)(uint16_t)my << 16) | (uint32_t)(uint16_t)mx;
            if (ev.button.button == SDL_BUTTON_LEFT) {
                if (down) g_mouse_mk |= 0x0001u; else g_mouse_mk &= ~0x0001u;
                g_vk_down[0x01] = down ? 1u : 0u;
                uint32_t msg = down ? ((ev.button.clicks >= 2) ? 0x0203u : 0x0201u) : 0x0202u;
                recomp_post_win32_msg(0, msg, g_mouse_mk, lp);
            } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                if (down) g_mouse_mk |= 0x0002u; else g_mouse_mk &= ~0x0002u;
                g_vk_down[0x02] = down ? 1u : 0u;
                recomp_post_win32_msg(0, down ? 0x0204u : 0x0205u, g_mouse_mk, lp);
            } else if (ev.button.button == SDL_BUTTON_MIDDLE) {
                if (down) g_mouse_mk |= 0x0010u; else g_mouse_mk &= ~0x0010u;
                g_vk_down[0x04] = down ? 1u : 0u;
                recomp_post_win32_msg(0, down ? 0x0207u : 0x0208u, g_mouse_mk, lp);
            }
        }
    }
    if (!out) return;
    out->mouse_dx = g_mouse_dx_acc;
    out->mouse_dy = g_mouse_dy_acc;
    g_mouse_dx_acc = 0;
    g_mouse_dy_acc = 0;
    int nkeys = 0;
    const Uint8 *ks = SDL_GetKeyboardState(&nkeys);
    for (int sc = 0; sc < nkeys; ++sc) {
        if (ks[sc]) {
            uint8_t dik = sdl_to_dik((SDL_Scancode)sc);
            if (dik) out->keys[dik] = 0x80u;
        }
    }
    Uint32 mb = SDL_GetMouseState(NULL, NULL);
    if (mb & SDL_BUTTON(1)) out->mouse_btn[0] = 0x80u;
    if (mb & SDL_BUTTON(3)) out->mouse_btn[1] = 0x80u;
    if (mb & SDL_BUTTON(2)) out->mouse_btn[2] = 0x80u;
    if (g_auto_demo) {
        if ((g_frame_count >= 15 && g_frame_count <= 20) ||
            (g_frame_count >= 75 && g_frame_count <= 80) ||
            (g_frame_count >= 135 && g_frame_count <= 140) ||
            (g_frame_count >= 195 && g_frame_count <= 200) ||
            (g_frame_count >= 255 && g_frame_count <= 260) ||
            (g_frame_count >= 315 && g_frame_count <= 320) ||
            (g_frame_count >= 375 && g_frame_count <= 380)) {
            out->keys[0x1C] = 0x80u; /* DIK_RETURN */
            out->keys[0x39] = 0x80u; /* DIK_SPACE */
        }
    }
    out->quit_requested = g_quit;
}

uint32_t hal_alloc_texture_id(void) {
    for (uint32_t i = 1; i < MAX_HAL_TEXTURES; ++i) {
        if (!g_tex_used[i]) {
            g_tex_used[i] = 1;
            return i;
        }
    }
    return 0;
}

void hal_free_texture_id(uint32_t tex_id) {
    if (tex_id == 0 || tex_id >= MAX_HAL_TEXTURES) return;
    if (g_ctx && g_gl_tex[tex_id]) {
        glDeleteTextures(1, &g_gl_tex[tex_id]);
        g_gl_tex[tex_id] = 0;
    }
    g_tex_used[tex_id] = 0;
}

void hal_upload_texture(uint32_t tex_id, int width, int height, const uint8_t *rgba8) {
    if (!g_ctx || tex_id == 0 || tex_id >= MAX_HAL_TEXTURES || width <= 0 || height <= 0) return;
    if (g_gl_tex[tex_id] == 0) {
        glGenTextures(1, &g_gl_tex[tex_id]);
    }
    glBindTexture(GL_TEXTURE_2D, g_gl_tex[tex_id]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba8);
}

void hal_clear(uint32_t flags, uint32_t argb, float z) {
    if (!g_ctx) return;
    GLbitfield mask = 0;
    if (flags & 1u) { /* D3DCLEAR_TARGET */
        float r = ((argb >> 16) & 0xFFu) / 255.0f;
        float g = ((argb >> 8) & 0xFFu) / 255.0f;
        float b = (argb & 0xFFu) / 255.0f;
        float a = ((argb >> 24) & 0xFFu) / 255.0f;
        glClearColor(r, g, b, a);
        mask |= GL_COLOR_BUFFER_BIT;
    }
    if (flags & 2u) { /* D3DCLEAR_ZBUFFER */
        glDepthMask(GL_TRUE);
        glClearDepth((double)z);
        mask |= GL_DEPTH_BUFFER_BIT;
    }
    if (mask) glClear(mask);
    glDepthMask(g_z_write ? GL_TRUE : GL_FALSE);
}

void hal_set_viewport(int x, int y, int w, int h) {
    if (!g_ctx || w <= 0 || h <= 0) return;
    g_width = w;
    g_height = h;
    SDL_GL_GetDrawableSize(g_win, &g_win_w, &g_win_h);
    glViewport(0, 0, g_win_w, g_win_h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho((double)x, (double)(x + w), (double)(y + h), (double)y, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

void hal_set_texture(int stage, uint32_t tex_id) {
    if (stage < 0 || stage >= 2) return;
    g_bound_tex[stage] = tex_id;
}

void hal_set_render_state(uint32_t state, uint32_t value) {
    float fval;
    memcpy(&fval, &value, 4);
    switch (state) {
        case 7:  g_z_enable = (value != 0); break;
        case 14: g_z_write = (value != 0); break;
        case 15: g_alpha_test = (value != 0); break;
        case 19: g_src_blend = value; break;
        case 20: g_dst_blend = value; break;
        case 24: g_alpha_ref = value & 0xFFu; break;
        case 25: g_alpha_func = value; break;
        case 27: g_alpha_blend = (value != 0); break;
        case 28: g_fog_enable = (value != 0); break;
        case 34: g_fog_color = value; break;
        case 35: g_fog_table_mode = value; break;
        case 36: g_fog_start = fval; break;
        case 37: g_fog_end = fval; break;
        case 41: g_colorkey_enable = (value != 0); break;
        default: break;
    }
}

void hal_set_texture_stage_state(int stage, uint32_t type, uint32_t value) {
    if (stage < 0 || stage >= 2) return;
    if (type == 1u) g_tex_color_op[stage] = value;
    else if (type == 13u) g_tex_addr_u[stage] = value;
    else if (type == 14u) g_tex_addr_v[stage] = value;
}

static void emit_vert(const HalVertex *v, int use_stage1) {
    uint8_t a = (uint8_t)((v->diffuse >> 24) & 0xFFu);
    uint8_t r = (uint8_t)((v->diffuse >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((v->diffuse >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(v->diffuse & 0xFFu);
    if (!g_alpha_blend) a = 255;
    glColor4ub(r, g, b, a);
    float q = (v->rhw > 1e-6f && v->rhw < 1e6f) ? v->rhw : 1.0f;
    glMultiTexCoord4f(GL_TEXTURE0, v->u * q, v->v * q, 0.0f, q);
    if (use_stage1) {
        glMultiTexCoord4f(GL_TEXTURE1, v->u2 * q, v->v2 * q, 0.0f, q);
    }
    float z = v->z;
    if (z < 0.0f) z = 0.0f;
    if (z > 1.0f) z = 1.0f;
    glVertex3f(v->x, v->y, -z);
}

void hal_draw_tlverts(uint32_t prim_type, const HalVertex *verts, uint32_t vcount,
                      const uint16_t *indices, uint32_t icount) {
    if (!g_ctx || !verts || vcount == 0) return;
    static int s_dbg = 0;
    if (s_dbg < 6 && g_frame_count >= 9) {
        s_dbg++;
        fprintf(stderr, "[hal] draw #%d frame=%d type=%u vcnt=%u tex=%u gltex=%u blend=%d(%u,%u) z=%d\n"
                "  v0=(%.1f,%.1f,%.3f rhw=%.3f col=0x%08x uv=%.2f,%.2f)\n"
                "  v1=(%.1f,%.1f,%.3f rhw=%.3f col=0x%08x uv=%.2f,%.2f)\n"
                "  v2=(%.1f,%.1f,%.3f rhw=%.3f col=0x%08x uv=%.2f,%.2f)\n",
                s_dbg, g_frame_count, prim_type, vcount, g_bound_tex[0],
                (g_bound_tex[0] < MAX_HAL_TEXTURES ? g_gl_tex[g_bound_tex[0]] : 0),
                g_alpha_blend, g_src_blend, g_dst_blend, g_z_enable,
                verts[0].x, verts[0].y, verts[0].z, verts[0].rhw, verts[0].diffuse, verts[0].u, verts[0].v,
                vcount > 1 ? verts[1].x : 0, vcount > 1 ? verts[1].y : 0, vcount > 1 ? verts[1].z : 0,
                vcount > 1 ? verts[1].rhw : 0, vcount > 1 ? verts[1].diffuse : 0, vcount > 1 ? verts[1].u : 0, vcount > 1 ? verts[1].v : 0,
                vcount > 2 ? verts[2].x : 0, vcount > 2 ? verts[2].y : 0, vcount > 2 ? verts[2].z : 0,
                vcount > 2 ? verts[2].rhw : 0, vcount > 2 ? verts[2].diffuse : 0, vcount > 2 ? verts[2].u : 0, vcount > 2 ? verts[2].v : 0);
    }

    if (g_z_enable) { glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); }
    else { glDisable(GL_DEPTH_TEST); }
    glDepthMask(g_z_write ? GL_TRUE : GL_FALSE);

    if (g_alpha_blend) {
        glEnable(GL_BLEND);
        glBlendFunc(d3d_blend_to_gl(g_src_blend), d3d_blend_to_gl(g_dst_blend));
    } else {
        glDisable(GL_BLEND);
    }

    if (g_alpha_test || g_colorkey_enable) {
        glEnable(GL_ALPHA_TEST);
        if (g_alpha_test) {
            GLenum fn = GL_GREATER;
            switch (g_alpha_func) {
                case 1: fn = GL_NEVER; break;
                case 2: fn = GL_LESS; break;
                case 3: fn = GL_EQUAL; break;
                case 4: fn = GL_LEQUAL; break;
                case 5: fn = GL_GREATER; break;
                case 6: fn = GL_NOTEQUAL; break;
                case 7: fn = GL_GEQUAL; break;
                case 8: fn = GL_ALWAYS; break;
            }
            glAlphaFunc(fn, g_alpha_ref / 255.0f);
        } else {
            glAlphaFunc(GL_GREATER, 0.01f);
        }
    } else {
        glDisable(GL_ALPHA_TEST);
    }

    g_frame_had_3d = 1;

    if (g_fog_enable && g_fog_table_mode != 0 && g_fog_end > g_fog_start && g_fog_end <= 1.01f) {
        GLfloat fc[4] = {
            ((g_fog_color >> 16) & 0xFFu) / 255.0f,
            ((g_fog_color >> 8) & 0xFFu) / 255.0f,
            (g_fog_color & 0xFFu) / 255.0f,
            1.0f
        };
        glEnable(GL_FOG);
        glFogi(GL_FOG_MODE, GL_LINEAR);
        glFogfv(GL_FOG_COLOR, fc);
        glFogf(GL_FOG_START, g_fog_start);
        glFogf(GL_FOG_END, g_fog_end);
    } else {
        glDisable(GL_FOG);
    }

    uint32_t tid0 = g_bound_tex[0];
    glActiveTexture(GL_TEXTURE0);
    if (tid0 > 0 && tid0 < MAX_HAL_TEXTURES && g_gl_tex[tid0] != 0 && g_tex_color_op[0] > 1u) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, g_gl_tex[tid0]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (g_tex_addr_u[0] == 3u) ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (g_tex_addr_v[0] == 3u) ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    } else {
        glDisable(GL_TEXTURE_2D);
    }

    uint32_t tid1 = g_bound_tex[1];
    int use_stage1 = (tid1 > 0 && tid1 < MAX_HAL_TEXTURES && g_gl_tex[tid1] != 0 && g_tex_color_op[1] > 1u);
    glActiveTexture(GL_TEXTURE1);
    if (use_stage1) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, g_gl_tex[tid1]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (g_tex_addr_u[1] == 3u) ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (g_tex_addr_v[1] == 3u) ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (g_tex_color_op[1] == 7u) ? GL_ADD : GL_MODULATE);
    } else {
        glDisable(GL_TEXTURE_2D);
    }
    glActiveTexture(GL_TEXTURE0);

    GLenum mode = GL_TRIANGLES;
    switch (prim_type) {
        case 1: mode = GL_POINTS; break;
        case 2: mode = GL_LINES; break;
        case 3: mode = GL_LINE_STRIP; break;
        case 4: mode = GL_TRIANGLES; break;
        case 5: mode = GL_TRIANGLE_STRIP; break;
        case 6: mode = GL_TRIANGLE_FAN; break;
    }

    glBegin(mode);
    if (indices && icount > 0) {
        for (uint32_t i = 0; i < icount; ++i) {
            if (indices[i] < vcount) emit_vert(&verts[indices[i]], use_stage1);
        }
    } else {
        for (uint32_t i = 0; i < vcount; ++i) {
            emit_vert(&verts[i], use_stage1);
        }
    }
    glEnd();
}

void hal_draw_backbuffer_2d(uint32_t tex_id) {
    if (!g_ctx || tex_id == 0 || tex_id >= MAX_HAL_TEXTURES || g_gl_tex[tex_id] == 0) return;
    if (g_frame_had_3d) return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_FOG);
    glActiveTexture(GL_TEXTURE1);
    glDisable(GL_TEXTURE_2D);
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, g_gl_tex[tex_id]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glColor4ub(255, 255, 255, 255);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(0.0f, 0.0f);
    glTexCoord2f(1.0f, 0.0f); glVertex2f((float)g_width, 0.0f);
    glTexCoord2f(1.0f, 1.0f); glVertex2f((float)g_width, (float)g_height);
    glTexCoord2f(0.0f, 1.0f); glVertex2f(0.0f, (float)g_height);
    glEnd();
}

static void save_ppm(const char *path) {
    uint8_t *rgb = (uint8_t *)malloc((size_t)g_width * (size_t)g_height * 3u);
    if (!rgb) return;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, g_width, g_height, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", g_width, g_height);
        for (int y = g_height - 1; y >= 0; --y) {
            fwrite(rgb + (size_t)y * (size_t)g_width * 3u, 1, (size_t)g_width * 3u, f);
        }
        fclose(f);
        fprintf(stderr, "[hal] Saved screenshot %s (%dx%d, frame #%d)\n", path, g_width, g_height, g_frame_count);
    }
    free(rgb);
}

int hal_present(void) {
    if (!g_ctx) return 0;
    g_frame_count++;
    g_frame_had_3d = 0;
    if (g_screenshot_path[0] && g_max_frames > 0 && g_frame_count == g_max_frames) {
        save_ppm(g_screenshot_path);
    }
    SDL_GL_SwapWindow(g_win);
    hal_poll_input(NULL);
    if (g_quit) return 1;
    if (g_max_frames > 0 && g_frame_count >= g_max_frames) return 1;
    return 0;
}

/* --------------------------------------------------------------------------
 * SDL2 Software PCM Audio Mixer (for DirectSound buffers)
 * -------------------------------------------------------------------------- */
typedef struct HalAudioBuf {
    int      used;
    uint8_t *pcm;
    uint32_t pcm_bytes;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t bits;
    double   play_pos;   /* in source frames */
    int      playing;
    int      loop;
    float    gain_l;
    float    gain_r;
    float    vol_linear;
    float    pan_norm;   /* -1..+1 */
} HalAudioBuf;

static HalAudioBuf g_abufs[MAX_AUDIO_BUFS];
static SDL_AudioDeviceID g_audio_dev = 0;
static const uint32_t g_out_rate = 44100u;

static void update_gains(HalAudioBuf *b) {
    float vl = b->vol_linear;
    float vr = b->vol_linear;
    if (b->pan_norm > 0.0f) vl *= (1.0f - b->pan_norm);
    if (b->pan_norm < 0.0f) vr *= (1.0f + b->pan_norm);
    b->gain_l = vl;
    b->gain_r = vr;
}

static void sdl_audio_callback(void *userdata, Uint8 *stream, int len) {
    (void)userdata;
    int nframes = len / 4; /* stereo S16 */
    int16_t *out = (int16_t *)stream;
    static float mix[8192 * 2];
    if (nframes > 8192) nframes = 8192;
    memset(mix, 0, (size_t)nframes * 2u * sizeof(float));

    for (int bi = 1; bi < MAX_AUDIO_BUFS; ++bi) {
        HalAudioBuf *b = &g_abufs[bi];
        if (!b->used || !b->playing || !b->pcm || b->pcm_bytes == 0) continue;
        uint32_t frame_bytes = (b->bits / 8u) * b->channels;
        if (frame_bytes == 0) continue;
        uint32_t total_frames = b->pcm_bytes / frame_bytes;
        if (total_frames == 0) continue;
        double step = (double)b->sample_rate / (double)g_out_rate;

        for (int i = 0; i < nframes; ++i) {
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
            const uint8_t *p = b->pcm + idx * frame_bytes;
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

    for (int i = 0; i < nframes * 2; ++i) {
        float v = mix[i] * 0.65f;
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        out[i] = (int16_t)(v * 32767.0f);
    }
}

void hal_audio_open_sdl(void) {
    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof(want));
    want.freq = (int)g_out_rate;
    want.format = AUDIO_S16LSB;
    want.channels = 2;
    want.samples = 1024;
    want.callback = sdl_audio_callback;
    g_audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g_audio_dev) {
        SDL_PauseAudioDevice(g_audio_dev, 0);
        fprintf(stderr, "[hal] SDL2 audio opened (%d Hz, %d ch)\n", have.freq, have.channels);
    } else {
        fprintf(stderr, "[hal] SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
    }
}

uint32_t hal_audio_create_buffer(uint32_t sample_rate, uint32_t channels, uint32_t bits_per_sample) {
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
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
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
    return id;
}

void hal_audio_upload_pcm(uint32_t buf_id, const uint8_t *data, uint32_t bytes) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS || !data || bytes == 0) return;
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        uint8_t *copy = (uint8_t *)realloc(b->pcm, bytes);
        if (copy) {
            memcpy(copy, data, bytes);
            b->pcm = copy;
            b->pcm_bytes = bytes;
        }
    }
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
}

void hal_audio_play(uint32_t buf_id, int loop) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        b->loop = loop ? 1 : 0;
        b->playing = 1;
    }
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
}

void hal_audio_stop(uint32_t buf_id) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) b->playing = 0;
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
}

void hal_audio_set_volume(uint32_t buf_id, int32_t dsound_mb) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        if (dsound_mb <= -10000) b->vol_linear = 0.0f;
        else if (dsound_mb >= 0) b->vol_linear = 1.0f;
        else b->vol_linear = powf(10.0f, (float)dsound_mb / 2000.0f);
        update_gains(b);
    }
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
}

void hal_audio_set_volume_linear(uint32_t buf_id, float vol) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        if (vol < 0.0f) vol = 0.0f;
        if (vol > 1.0f) vol = 1.0f;
        b->vol_linear = vol;
        update_gains(b);
    }
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
}

void hal_audio_set_pan(uint32_t buf_id, int32_t dsound_pan) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        float p = (float)dsound_pan / 10000.0f;
        if (p < -1.0f) p = -1.0f;
        if (p > 1.0f) p = 1.0f;
        b->pan_norm = p;
        update_gains(b);
    }
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
}

void hal_audio_set_frequency(uint32_t buf_id, uint32_t hz) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS || hz < 100u || hz > 192000u) return;
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) b->sample_rate = hz;
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
}

void hal_audio_set_play_pos(uint32_t buf_id, uint32_t byte_pos) {
    if (buf_id == 0 || buf_id >= MAX_AUDIO_BUFS) return;
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        uint32_t fb = (b->bits / 8u) * b->channels;
        if (fb > 0) b->play_pos = (double)(byte_pos / fb);
    }
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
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
    if (g_audio_dev) SDL_LockAudioDevice(g_audio_dev);
    HalAudioBuf *b = &g_abufs[buf_id];
    if (b->used) {
        free(b->pcm);
        memset(b, 0, sizeof(*b));
    }
    if (g_audio_dev) SDL_UnlockAudioDevice(g_audio_dev);
}
