/* On-screen keyboard for gamepads (issue #20): Select shows it over the
 * picture, the D-pad picks a key, A presses it and Y moves the keyboard
 * between the bottom and the top of the screen. While it is shown, port 1's
 * pad drives the keyboard and nothing else. */

#include <string.h>

#include "libretro.h"
#include "libretro_dosbox.h"
#include "libretro_vkbd.h"

#include "dosbox.h"
#include "keyboard.h"

/* the BIOS's 8x8 font (code page 437) */
extern Bit8u int10_font_08[256 * 8];

bool vkbd_enabled = true;

struct VKey
{
    const char *label;
    KBD_KEYS key;
    unsigned width; /* in quarters of a key; each row is 60 */
};

static const VKey row0[] = {
    { "Esc", KBD_esc, 4 }, { "F1", KBD_f1, 4 }, { "F2", KBD_f2, 4 }, { "F3", KBD_f3, 4 },
    { "F4", KBD_f4, 4 }, { "F5", KBD_f5, 4 }, { "F6", KBD_f6, 4 }, { "F7", KBD_f7, 4 },
    { "F8", KBD_f8, 4 }, { "F9", KBD_f9, 4 }, { "F10", KBD_f10, 4 }, { "F11", KBD_f11, 4 },
    { "F12", KBD_f12, 4 }, { "Ins", KBD_insert, 4 }, { "Del", KBD_delete, 4 },
};
static const VKey row1[] = {
    { "`", KBD_grave, 4 }, { "1", KBD_1, 4 }, { "2", KBD_2, 4 }, { "3", KBD_3, 4 },
    { "4", KBD_4, 4 }, { "5", KBD_5, 4 }, { "6", KBD_6, 4 }, { "7", KBD_7, 4 },
    { "8", KBD_8, 4 }, { "9", KBD_9, 4 }, { "0", KBD_0, 4 }, { "-", KBD_minus, 4 },
    { "=", KBD_equals, 4 }, { "Bksp", KBD_backspace, 8 },
};
static const VKey row2[] = {
    { "Tab", KBD_tab, 6 }, { "Q", KBD_q, 4 }, { "W", KBD_w, 4 }, { "E", KBD_e, 4 },
    { "R", KBD_r, 4 }, { "T", KBD_t, 4 }, { "Y", KBD_y, 4 }, { "U", KBD_u, 4 },
    { "I", KBD_i, 4 }, { "O", KBD_o, 4 }, { "P", KBD_p, 4 }, { "[", KBD_leftbracket, 4 },
    { "]", KBD_rightbracket, 4 }, { "\\", KBD_backslash, 6 },
};
static const VKey row3[] = {
    { "Caps", KBD_capslock, 7 }, { "A", KBD_a, 4 }, { "S", KBD_s, 4 }, { "D", KBD_d, 4 },
    { "F", KBD_f, 4 }, { "G", KBD_g, 4 }, { "H", KBD_h, 4 }, { "J", KBD_j, 4 },
    { "K", KBD_k, 4 }, { "L", KBD_l, 4 }, { ";", KBD_semicolon, 4 }, { "'", KBD_quote, 4 },
    { "Enter", KBD_enter, 9 },
};
static const VKey row4[] = {
    { "Shift", KBD_leftshift, 5 }, { "Z", KBD_z, 4 }, { "X", KBD_x, 4 }, { "C", KBD_c, 4 },
    { "V", KBD_v, 4 }, { "B", KBD_b, 4 }, { "N", KBD_n, 4 }, { "M", KBD_m, 4 },
    { ",", KBD_comma, 4 }, { ".", KBD_period, 4 }, { "/", KBD_slash, 4 },
    { "Sh", KBD_rightshift, 3 }, { "\x18", KBD_up, 4 }, { "PgU", KBD_pageup, 4 },
    { "PgD", KBD_pagedown, 4 },
};
static const VKey row5[] = {
    { "Ctrl", KBD_leftctrl, 6 }, { "Alt", KBD_leftalt, 6 }, { "Space", KBD_space, 24 },
    { "Home", KBD_home, 4 }, { "End", KBD_end, 4 }, { "\x1b", KBD_left, 4 },
    { "\x19", KBD_down, 4 }, { "\x1a", KBD_right, 4 }, { "Pau", KBD_pause, 4 },
};

static const struct { const VKey *keys; unsigned count; } rows[] = {
    { row0, sizeof(row0) / sizeof(row0[0]) },
    { row1, sizeof(row1) / sizeof(row1[0]) },
    { row2, sizeof(row2) / sizeof(row2[0]) },
    { row3, sizeof(row3) / sizeof(row3[0]) },
    { row4, sizeof(row4) / sizeof(row4[0]) },
    { row5, sizeof(row5) / sizeof(row5[0]) },
};
static const unsigned row_count = sizeof(rows) / sizeof(rows[0]);
static const unsigned row_quarters = 60;

static bool visible;
static bool at_top;
static unsigned cur_row = 2;
static unsigned cur_col = 1;

/* the key A holds down, and the modifiers latched for the next key */
static KBD_KEYS held_key = KBD_NONE;
static bool latched[KBD_LAST];

static bool prev_select, prev_a, prev_y;
static unsigned repeat_dir;
static unsigned repeat_frames;

static bool is_modifier(KBD_KEYS key)
{
    return key == KBD_leftshift || key == KBD_rightshift || key == KBD_leftctrl ||
           key == KBD_rightctrl || key == KBD_leftalt || key == KBD_rightalt;
}

static void release_latched(void)
{
    for (unsigned i = 0; i < KBD_LAST; i++)
    {
        if (latched[i])
        {
            KEYBOARD_AddKey((KBD_KEYS)i, false);
            latched[i] = false;
        }
    }
}

static void release_all(void)
{
    if (held_key != KBD_NONE)
    {
        KEYBOARD_AddKey(held_key, false);
        held_key = KBD_NONE;
    }
    release_latched();
}

static unsigned key_start(unsigned row, unsigned col)
{
    unsigned q = 0;
    for (unsigned i = 0; i < col; i++)
        q += rows[row].keys[i].width;
    return q;
}

/* the key of a row under the middle of the current one, for moving up and down */
static unsigned col_at(unsigned row, unsigned quarter2)
{
    unsigned q = 0;
    for (unsigned i = 0; i < rows[row].count; i++)
    {
        q += rows[row].keys[i].width;
        if (quarter2 < q * 2)
            return i;
    }
    return rows[row].count - 1;
}

static void move(unsigned dir)
{
    const unsigned middle2 = key_start(cur_row, cur_col) * 2 + rows[cur_row].keys[cur_col].width;
    switch (dir)
    {
    case RETRO_DEVICE_ID_JOYPAD_LEFT:
        cur_col = cur_col ? cur_col - 1 : rows[cur_row].count - 1;
        break;
    case RETRO_DEVICE_ID_JOYPAD_RIGHT:
        cur_col = cur_col + 1 < rows[cur_row].count ? cur_col + 1 : 0;
        break;
    case RETRO_DEVICE_ID_JOYPAD_UP:
        cur_row = cur_row ? cur_row - 1 : row_count - 1;
        cur_col = col_at(cur_row, middle2);
        break;
    case RETRO_DEVICE_ID_JOYPAD_DOWN:
        cur_row = cur_row + 1 < row_count ? cur_row + 1 : 0;
        cur_col = col_at(cur_row, middle2);
        break;
    }
}

bool VKBD_Visible(void)
{
    return visible;
}

void VKBD_Disable(void)
{
    if (visible)
        release_all();
    visible = false;
}

void VKBD_Input(void)
{
    if (!vkbd_enabled)
    {
        VKBD_Disable();
        prev_select = false;
        return;
    }

    const bool select = input_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT) != 0;
    if (select && !prev_select)
    {
        if (visible)
            VKBD_Disable();
        else
        {
            visible = true;
            /* a button held while it opens must not type */
            prev_a = true;
            prev_y = true;
            repeat_dir = 0;
        }
    }
    prev_select = select;
    if (!visible)
        return;

    /* the D-pad: one step, then a step every few frames while held */
    static const unsigned dirs[] = {
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
        RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT,
    };
    unsigned dir = 0;
    for (unsigned i = 0; i < 4; i++)
    {
        if (input_cb(0, RETRO_DEVICE_JOYPAD, 0, dirs[i]))
        {
            dir = dirs[i] + 1;
            break;
        }
    }
    if (dir && dir != repeat_dir)
    {
        move(dir - 1);
        repeat_frames = 15;
    }
    else if (dir && --repeat_frames == 0)
    {
        move(dir - 1);
        repeat_frames = 4;
    }
    repeat_dir = dir;

    const bool y = input_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y) != 0;
    if (y && !prev_y)
        at_top = !at_top;
    prev_y = y;

    const bool a = input_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A) != 0;
    if (a && !prev_a)
    {
        const KBD_KEYS key = rows[cur_row].keys[cur_col].key;
        if (is_modifier(key))
        {
            /* held until the next key is typed, or pressed again */
            latched[key] = !latched[key];
            KEYBOARD_AddKey(key, latched[key]);
        }
        else
        {
            held_key = key;
            KEYBOARD_AddKey(key, true);
        }
    }
    else if (!a && prev_a && held_key != KBD_NONE)
    {
        KEYBOARD_AddKey(held_key, false);
        held_key = KBD_NONE;
        release_latched();
    }
    prev_a = a;
}

static uint32_t composed[1024 * 768];

static void fill(unsigned W, unsigned x0, unsigned y0, unsigned w, unsigned h, uint32_t color)
{
    for (unsigned y = y0; y < y0 + h; y++)
        for (unsigned x = x0; x < x0 + w; x++)
            composed[y * W + x] = color;
}

static void text(unsigned W, unsigned x0, unsigned y0, const char *s, uint32_t color)
{
    for (; *s; s++, x0 += 8)
    {
        const Bit8u *glyph = &int10_font_08[(Bit8u)*s * 8];
        for (unsigned y = 0; y < 8; y++)
            for (unsigned x = 0; x < 8; x++)
                if (glyph[y] & (0x80 >> x))
                    composed[(y0 + y) * W + x0 + x] = color;
    }
}

void VKBD_Present(const Bit8u *frame, bool changed, unsigned w, unsigned h, unsigned pitch)
{
    if (!visible)
    {
        video_cb(changed ? frame : NULL, w, h, pitch);
        return;
    }

    /* small modes are doubled, so that the 8x8 labels fit on the keys */
    const unsigned k = (w < 640 && w * 2 <= 1024 && h * 2 <= 768) ? 2 : 1;
    const unsigned W = w * k, H = h * k;
    for (unsigned y = 0; y < H; y++)
    {
        const uint32_t *src = (const uint32_t *)(frame + (y / k) * pitch);
        uint32_t *dst = &composed[y * W];
        if (k == 1)
            memcpy(dst, src, w * 4);
        else
            for (unsigned x = 0; x < W; x++)
                dst[x] = src[x >> 1];
    }

    const unsigned row_h = 14;
    const unsigned kb_h = row_count * row_h + 4;
    if (kb_h <= H)
    {
        const unsigned top = at_top ? 0 : H - kb_h;
        /* the picture behind it, dimmed */
        for (unsigned y = top; y < top + kb_h; y++)
            for (unsigned x = 0; x < W; x++)
                composed[y * W + x] = (composed[y * W + x] >> 2) & 0x3f3f3f;

        for (unsigned r = 0; r < row_count; r++)
        {
            unsigned q = 0;
            for (unsigned c = 0; c < rows[r].count; c++)
            {
                const VKey &key = rows[r].keys[c];
                const unsigned x0 = 2 + q * (W - 4) / row_quarters;
                const unsigned x1 = 2 + (q + key.width) * (W - 4) / row_quarters;
                const unsigned y0 = top + 2 + r * row_h;
                q += key.width;

                uint32_t color = 0x404040;
                if (latched[key.key] || held_key == key.key)
                    color = 0xc08020;
                if (r == cur_row && c == cur_col)
                    color = 0x2860c8;
                fill(W, x0 + 1, y0 + 1, x1 - x0 - 2, row_h - 2, color);

                const unsigned tw = (unsigned)strlen(key.label) * 8;
                if (tw <= x1 - x0)
                    text(W, x0 + (x1 - x0 - tw) / 2, y0 + (row_h - 8) / 2, key.label, 0xffffff);
            }
        }
    }

    video_cb(composed, W, H, W * 4);
}
