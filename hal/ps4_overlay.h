#ifndef RECOMP_PS4_OVERLAY_H
#define RECOMP_PS4_OVERLAY_H

#include "gpu.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int      g_ovl_open = 0;
static int      g_ovl_cursor = 0;
static int      g_ovl_aspect_43 = 1;    /* 1 = 4:3 Pillarbox (native SC), 0 = 16:9 Wide */
static int      g_ovl_cursor_speed = 1; /* 0 = Slow, 1 = Normal, 2 = Fast */

/* Queued text/cheat injection buffer ('\n' = VK_RETURN) */
static char     g_ovl_type_buf[128];
static size_t   g_ovl_type_pos = 0;
static size_t   g_ovl_type_len = 0;
static int      g_ovl_type_delay = 0;

static void ovl_queue_text(const char *s) {
    if (!s) return;
    size_t n = strlen(s);
    if (n >= sizeof(g_ovl_type_buf)) n = sizeof(g_ovl_type_buf) - 1;
    memcpy(g_ovl_type_buf, s, n);
    g_ovl_type_buf[n] = '\0';
    g_ovl_type_pos = 0;
    g_ovl_type_len = n;
    g_ovl_type_delay = 2;
}

/* Minimal 5x7 bitmap font (rows 0..6, bit 4 = left .. bit 0 = right) */
static void ovl_glyph(char ch, uint8_t rows[7]) {
    memset(rows, 0, 7);
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    static const struct { char c; uint8_t r[7]; } tbl[] = {
        {'A',{0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B',{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
        {'C',{0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D',{0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
        {'E',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
        {'G',{0x0E,0x11,0x10,0x17,0x11,0x11,0x0E}}, {'H',{0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
        {'I',{0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J',{0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
        {'K',{0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L',{0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
        {'M',{0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N',{0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
        {'O',{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P',{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
        {'Q',{0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R',{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
        {'S',{0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T',{0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
        {'U',{0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V',{0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
        {'W',{0x11,0x11,0x11,0x15,0x15,0x1B,0x11}}, {'X',{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
        {'Y',{0x11,0x11,0x0A,0x04,0x04,0x04,0x04}}, {'Z',{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
        {'0',{0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1',{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
        {'2',{0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}}, {'3',{0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
        {'4',{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5',{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
        {'6',{0x0E,0x10,0x10,0x1E,0x11,0x11,0x0E}}, {'7',{0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
        {'8',{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9',{0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E}},
        {':',{0x00,0x04,0x04,0x00,0x04,0x04,0x00}}, {'-',{0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
        {'/',{0x01,0x02,0x02,0x04,0x08,0x08,0x10}}, {'+',{0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
        {'(',{0x02,0x04,0x08,0x08,0x08,0x04,0x02}}, {')',{0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
        {'>',{0x10,0x08,0x04,0x02,0x04,0x08,0x10}}, {'.',{0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); ++i) {
        if (tbl[i].c == ch) { memcpy(rows, tbl[i].r, 7); return; }
    }
}

#define OVL_ITEM_COUNT 9

static void ovl_handle_input(uint32_t prev, uint32_t curr,
                             uint32_t btn_l3, uint32_t btn_r3,
                             uint32_t btn_up, uint32_t btn_down,
                             uint32_t btn_cross, uint32_t btn_circle) {
    int prev_combo = ((prev & btn_l3) && (prev & btn_r3));
    int curr_combo = ((curr & btn_l3) && (curr & btn_r3));
    if (curr_combo && !prev_combo) {
        g_ovl_open = !g_ovl_open;
        return;
    }
    if (!g_ovl_open) return;

    uint32_t pressed = curr & ~prev;
    if (pressed & btn_up) {
        g_ovl_cursor = (g_ovl_cursor + OVL_ITEM_COUNT - 1) % OVL_ITEM_COUNT;
    }
    if (pressed & btn_down) {
        g_ovl_cursor = (g_ovl_cursor + 1) % OVL_ITEM_COUNT;
    }
    if (pressed & btn_circle) {
        g_ovl_open = 0;
        return;
    }
    if (pressed & btn_cross) {
        switch (g_ovl_cursor) {
            case 0: g_ovl_aspect_43 = !g_ovl_aspect_43; break;
            case 1: g_ovl_cursor_speed = (g_ovl_cursor_speed + 1) % 3; break;
            case 2: ovl_queue_text("Commander\n"); g_ovl_open = 0; break;
            case 3: ovl_queue_text("\npower overwhelming\n"); g_ovl_open = 0; break;
            case 4: ovl_queue_text("\nshow me the money\n"); g_ovl_open = 0; break;
            case 5: ovl_queue_text("\nblack sheep wall\n"); g_ovl_open = 0; break;
            case 6: ovl_queue_text("\noperation cwal\n"); g_ovl_open = 0; break;
            case 7: ovl_queue_text("\nthere is no cow level\n"); g_ovl_open = 0; break;
            case 8: g_ovl_open = 0; break;
        }
    }
}

typedef void (*OvlRectFn)(float x0, float y0, float x1, float y1, float r, float g, float b, float a);

static void ovl_draw_text(OvlRectFn rect, float x, float y, float px, float py,
                          const char *s, float r, float g, float b, float a) {
    for (; *s; ++s, x += px * 6.0f) {
        if (*s == ' ') continue;
        uint8_t rows[7];
        ovl_glyph(*s, rows);
        for (int ry = 0; ry < 7; ++ry) {
            for (int rx = 0; rx < 5; ++rx) {
                if (rows[ry] & (1u << (4 - rx))) {
                    float gx = x + rx * px;
                    float gy = y + ry * py;
                    rect(gx, gy, gx + px, gy + py, r, g, b, a);
                }
            }
        }
    }
}

static void ovl_render_menu(OvlRectFn rect) {
    if (!g_ovl_open) return;
    /* Coordinates in NDC [-1..+1] */
    rect(-0.62f, -0.70f, 0.62f, 0.70f, 0.00f, 0.72f, 1.00f, 0.90f); /* Cyan border */
    rect(-0.60f, -0.68f, 0.60f, 0.68f, 0.03f, 0.05f, 0.10f, 0.94f); /* Dark panel */

    ovl_draw_text(rect, -0.52f, -0.60f, 0.0055f, 0.0095f, "STARCRAFT PS4 MENU (L3+R3)", 0.25f, 0.88f, 1.00f, 1.0f);
    rect(-0.54f, -0.49f, 0.54f, -0.48f, 0.15f, 0.55f, 0.75f, 0.8f);

    const char *speeds[3] = { "SLOW", "NORMAL", "FAST" };
    const char *labels[OVL_ITEM_COUNT];
    char b0[48], b1[48];
    snprintf(b0, sizeof(b0), "ASPECT RATIO: %s", g_ovl_aspect_43 ? "4:3 PILLAR" : "16:9 WIDE");
    snprintf(b1, sizeof(b1), "CURSOR SPEED: %s", speeds[g_ovl_cursor_speed % 3]);
    labels[0] = b0;
    labels[1] = b1;
    labels[2] = "TYPE NAME: COMMANDER";
    labels[3] = "CHEAT: POWER OVERWHELMING";
    labels[4] = "CHEAT: SHOW ME THE MONEY";
    labels[5] = "CHEAT: BLACK SHEEP WALL";
    labels[6] = "CHEAT: OPERATION CWAL";
    labels[7] = "CHEAT: THERE IS NO COW LEVEL";
    labels[8] = "CLOSE MENU";

    for (int i = 0; i < OVL_ITEM_COUNT; ++i) {
        float y = -0.41f + i * 0.105f;
        int sel = (i == g_ovl_cursor);
        if (sel) {
            rect(-0.55f, y - 0.015f, 0.55f, y + 0.075f, 0.08f, 0.35f, 0.55f, 0.85f);
            ovl_draw_text(rect, -0.52f, y, 0.0048f, 0.0085f, ">", 1.0f, 0.85f, 0.2f, 1.0f);
        }
        ovl_draw_text(rect, -0.47f, y, 0.0048f, 0.0085f, labels[i],
                      sel ? 1.0f : 0.82f, sel ? 0.98f : 0.86f, sel ? 0.80f : 0.92f, 1.0f);
    }

    ovl_draw_text(rect, -0.52f, 0.58f, 0.0040f, 0.0070f, "X: SELECT  O: CLOSE  L2: PRECISION", 0.55f, 0.70f, 0.82f, 1.0f);
}

#endif /* RECOMP_PS4_OVERLAY_H */
