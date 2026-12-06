/* Shared touchscreen layout, drawing and hit testing for the raw Nano surface. */
typedef struct {
    int x, y;
} Point;
typedef struct {
    unsigned key;
    int x, y, rx, ry;
    const char *label;
} Button;
static Button buttons[11]; /* Four faces, four shoulders, Start, Select and Turn. */
static unsigned button_count;
static Point pad;
typedef enum { SAVE_IDLE, SAVE_OK, SAVE_FAILED } SaveStatus;
static SaveStatus save_status;
static void button(unsigned key, int x, int y, int rx, int ry, const char *name) {
    buttons[button_count++] = (Button){key, x, y, rx, ry, name};
}
#ifdef NANO_PS1_DISC
static const struct {
    unsigned key;
    int dx, dy;
    uint32_t color;
    uint16_t rows[9];
} ps_faces[] = {
    {PS_TRIANGLE, 0, -1, 0xff80e6ba, {0x010, 0x028, 0x028, 0x044, 0x044, 0x082, 0x082, 0x101, 0x1ff}},
    {PS_CIRCLE,   1,  0, 0xffff908a, {0x038, 0x0c6, 0x082, 0x101, 0x101, 0x101, 0x082, 0x0c6, 0x038}},
    {PS_CROSS,    0,  1, 0xff8dc6ff, {0x101, 0x082, 0x044, 0x028, 0x010, 0x028, 0x044, 0x082, 0x101}},
    {PS_SQUARE,  -1,  0, 0xffffa9d7, {0x1ff, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x1ff}},
};

static void ps_layout(void) {
    /* The diamond extends 30 pixels to each button centre, plus its radius. */
    int face_x = w - 1 - NANO_CORNER_MARGIN - 48;
    int face_y = h - 1 - NANO_CORNER_MARGIN - 48;
    for (unsigned i = 0; i < 4; ++i)
        button(ps_faces[i].key, face_x + 30 * ps_faces[i].dx, face_y + 30 * ps_faces[i].dy, 18, 18, NULL);
    int shoulder_y = wide ? h / 12 : gh + 20;
    int inner_x = wide ? 26 : 74;
    int inner_y = wide ? shoulder_y + 34 * h / 240 : shoulder_y;
    button(PS_L2, 26, shoulder_y, 22, 13, "L2");
    button(PS_R2, w - 26, shoulder_y, 22, 13, "R2");
    button(PS_L1, inner_x, inner_y, 22, 13, "L1");
    button(PS_R1, w - inner_x, inner_y, 22, 13, "R1");

}
static void ps_symbol(const Button *b) {
    for (unsigned i = 0; i < 4; ++i) {
        if (ps_faces[i].key != b->key)
            continue;
        for (int y = 0; y < 18; ++y)
            for (int x = 0; x < 18; ++x)
                if (ps_faces[i].rows[y / 2] & (0x100u >> (x / 2)))
                    dot(b->x + x - 9, b->y + y - 9, ps_faces[i].color);
        return;
    }
}
#endif
static void arrange_controls(void) {
    button_count = 0;
#ifndef NANO_FIXED_LANDSCAPE
    button(TURN, wide ? NANO_RAIL_X : w/2, nano_rotate_y(wide,h,gh),
           NANO_ROTATE_RADIUS, NANO_ROTATE_RADIUS, NULL);
#endif
    if (ps1_demo) return;
    pad = (Point){NANO_CORNER_MARGIN + 38, h - 1 - NANO_CORNER_MARGIN - 38};
#ifdef NANO_PS1_DISC
    ps_layout();
#else
    int ax = w - 1 - NANO_CORNER_MARGIN - 19;
    int by = h - 1 - NANO_CORNER_MARGIN - 18;
    button(B, ax - 41, by, 18, 18, "B");
    button(A, ax, by - 24, 19, 19, "A");
    if (has_save)
        button(SAVE, w - 19, nano_rotate_y(wide,h,gh), 15, 9, NULL);
    if (shoulders) {
        int y = wide ? 20 : gh + 22;
        button(L, 18, y, 15, 12, "L");
        button(R, w - 19, y, 15, 12, "R");
    }
#endif
    button(SELECT, w / 2 - NANO_SYSTEM_GAP, NANO_SYSTEM_Y, 27, NANO_SYSTEM_RY, "SELECT");
    button(START, w / 2 + NANO_SYSTEM_GAP, NANO_SYSTEM_Y, 24, NANO_SYSTEM_RY, "START");
}
static bool inside(int dx, int dy, int rx, int ry) {
    if (abs(dx) > rx || abs(dy) > ry)
        return false;
    if (rx != ry) {
        int edge = abs(dx) - (rx - ry);
        dx = edge > 0 ? edge : 0;
    }
    return dx * dx + dy * dy <= ry * ry;
}
static void shape(int cx, int cy, int rx, int ry, uint32_t fill, bool rectangular) {
    for (int y = -ry; y <= ry; ++y)
        for (int x = -rx; x <= rx; ++x)
            if (rectangular || inside(x, y, rx, ry)) dot(cx+x, cy+y, fill);
}
static const uint16_t save_glyphs[][15] = {
    [SAVE_IDLE] = { /* Floppy disk with shutter and label */
        0x0000, 0x3ff0, 0x3038, 0x30bc, 0x30b6, 0x3036, 0x3ff6, 0x3ffe,
        0x380e, 0x380e, 0x3bee, 0x380e, 0x380e, 0x3ffe, 0x0000
    },
    [SAVE_OK] = { /* Check mark */
        0x0000, 0x0000, 0x0000, 0x0006, 0x000e, 0x001c, 0x0038, 0x1870,
        0x1ce0, 0x0fc0, 0x0780, 0x0300, 0x0000, 0x0000, 0x0000
    },
    [SAVE_FAILED] = { /* Cross */
        0x0000, 0x0000, 0x180c, 0x1c1c, 0x0e38, 0x0770, 0x03e0, 0x01c0,
        0x03e0, 0x0770, 0x0e38, 0x1c1c, 0x180c, 0x0000, 0x0000
    },
};
static void draw_icon(int cx, int cy, const uint16_t rows[15], uint32_t ink) {
    for (int y = 0; y < 15; ++y)
        for (int x = 0; x < 15; ++x)
            if (rows[y] & (0x4000u >> x))
                dot(cx + x - 7, cy + y - 7, ink);
}
static void overlay(unsigned keys) {
    if (!ps1_demo) {
        shape(pad.x, pad.y, 38, 38, NANO_CONTROL_FILL, false);
        for (int i = 0; i < 4; i++) {
            unsigned key = (unsigned[]){UP, RIGHT, DOWN, LEFT}[i];
            for (int d = 0; d < 8; d++)
                for (int a = -d; a <= d; a++) {
                    int dx = a, dy = d - 28;
                    for (int j = 0; j < i; j++) {
                        int t = dx;
                        dx = -dy;
                        dy = t;
                    }
                    dot(pad.x + dx, pad.y + dy, (keys & key) ? aqua : white);
                }
        }
    }
    for (unsigned i = 0; i < button_count; i++) {
        Button b = buttons[i];
        bool rectangular = b.key == START || b.key == SELECT;
        uint32_t fill = b.key == TURN ? NANO_ROTATE_FILL : NANO_CONTROL_FILL;
        shape(b.x, b.y, b.rx, b.ry, keys & b.key ? NANO_CONTROL_PRESSED : fill, rectangular);
        if (rectangular) {
            const char *caption = b.label;
            int x0 = b.x - ((int)strlen(caption)*6-1)/2;
            for (const char *ch=caption; *ch; ++ch, x0+=6) {
                const uint8_t *rows=nano_system_letter(*ch);
                for (int y=0;y<7;y++)
                    for (int x=0;x<5;x++)
                        if (rows[y] & (16u>>x)) dot(x0+x,b.y+y-3,white);
            }
            continue;
        }
        if (b.key == TURN) {
            draw_icon(b.x, b.y, nano_rotate_glyph, NANO_ROTATE_INK);
            continue;
        }
        if (b.key == SAVE) {
            static const uint32_t ink[] = {
                [SAVE_IDLE] = 0xfffaf8e9, [SAVE_OK] = 0xff66e7d2, [SAVE_FAILED] = 0xffff908a,
            };
            draw_icon(b.x, b.y, save_glyphs[save_status], ink[save_status]);
            continue;
        }
#ifdef NANO_PS1_DISC
        if (!b.label) {
            ps_symbol(&b);
            continue;
        }
#endif
        label(b.x, b.y, b.label, white);
    }
}
static int button_score(Button b, int dx, int dy) {
    bool system = b.key == START || b.key == SELECT;
#if defined(NANO_ADVANCE) || defined(NANO_POCKET)
    /* The top edge and the outside of the face cluster are free for
       near misses. Visible neighbours still win in the shared space. */
    if (system || b.key == A || b.key == B)
        return nano_padded_score(dx, dy, b.rx, b.ry, system, system ? 34 : 42);
#endif
    return system ? nano_system_score(dx, dy, b.rx, b.ry)
                  : nano_touch_score(dx, dy, b.rx, b.ry, false);
}
static unsigned input(int nx, int ny) {
    int x = wide ? ny : nx, y = wide ? nw - 1 - nx : ny;
    int dx = x - pad.x, dy = y - pad.y;
    int best = ps1_demo ? NANO_TOUCH_MISS : nano_touch_score(dx, dy, 38, 38, false);
    unsigned key = 0;
    for (unsigned i = 0; i < button_count; ++i) {
        Button b = buttons[i];
        int dx = x-b.x, dy = y-b.y;
        int score = button_score(b, dx, dy);
        if (b.key == TURN || b.key == SAVE)
            score = nano_touch_command_score(score);
        if (score < best) {
            key = b.key;
            best = score;
        }
    }
    if (key || best == NANO_TOUCH_MISS)
        return key;
    unsigned mask = 0;
    if (abs(dx) > 6 && 2 * abs(dx) >= abs(dy))
        mask |= dx < 0 ? LEFT : RIGHT;
    if (abs(dy) > 6 && 2 * abs(dy) >= abs(dx))
        mask |= dy < 0 ? UP : DOWN;
    return mask;
}
