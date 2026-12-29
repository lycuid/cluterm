#include <cluterm.h>
#include <cluterm/handlers/mouse.h>
#include <cluterm/utf8.h>
#include <stdio.h>

static inline int with_mods(int button, ClutermMod mod)
{
    if (IS_SET(mod, CLUTERM_MOD_SHIFT))
        SET(button, 4);
    if (IS_SET(mod, CLUTERM_MOD_ALT))
        SET(button, 8);
    if (IS_SET(mod, CLUTERM_MOD_CTRL))
        SET(button, 16);
    return button;
}

static inline size_t encode_sgrpixel(char *buffer, int cb, int x, int y,
                                     bool pressed)
{
    // hovering state (no button pressed).
    bool hovering = IS_SET(cb, 3) && IS_SET(cb, 32);

    // reporting 'm' strictly for release, else report with 'M'.
    char final = hovering || pressed ? 'M' : 'm';

    return sprintf(buffer, "\x1b[<%d;%d;%d%c", cb, x, y, final);
}

static inline size_t encode_x10(char *buffer, int cb, int cx, int cy)
{
    buffer[0] = '\x1b';
    buffer[1] = '[';
    buffer[2] = 'M';
    buffer[3] = 32 + cb;
    buffer[4] = 32 + cx;
    buffer[5] = 32 + cy;
    return 6;
}

static inline size_t encode_utf8(char *buffer, int cb, int cx, int cy)
{
    if (cy > 2015 || cx > 2015)
        return 0;

    UTF8_String ucb = {0}, ux = {0}, uy = {0};
    utf8_encode(32 + cb, ucb);
    utf8_encode(32 + cx, ux);
    utf8_encode(32 + cy, uy);

    memcpy(buffer, "\x1b[M", 3);
    strcat(buffer, ucb);
    strcat(buffer, ux);
    strcat(buffer, uy);
    return strlen(buffer);
}

static inline size_t encode_urxvt(char *buffer, int cb, int cx, int cy)
{
    return sprintf(buffer, "\x1b[%d;%d;%dM", cb, cx, cy);
}

static inline size_t encode(Cluterm *term, char *buffer, int cb,
                            const ClutermMouse *m)
{
    int cy = m->gridy + 1, cx = m->gridx + 1; // 1 based for cell grid.

    switch (term->mouse_report.encoding) {
    case ENC_LEGACY: {
        if (!m->pressed)
            cb = (cb & ~3) | 3;
        return encode_x10(buffer, cb, cx, cy);
    } break;
    case ENC_UTF8: {
        if (!m->pressed)
            cb = (cb & ~3) | 3;
        return encode_utf8(buffer, cb, cx, cy);
    } break;
    case ENC_SGRPIXEL: cx = m->x, cy = m->y; // fallthrough
    case ENC_SGR: return encode_sgrpixel(buffer, cb, cx, cy, m->pressed);
    case ENC_URXVT: {
        if (!m->pressed)
            cb = (cb & ~3) | 3;
        return encode_urxvt(buffer, cb, cx, cy);
    } break;
    }
    return 0;
}

static inline void report(Cluterm *term, int cb, const ClutermMouse *m)
{
    char buffer[32] = {0};
    size_t n        = encode(term, buffer, cb, m);
    if (n > 0 && memcmp(buffer, term->mouse_report.previous_report, n) != 0)
        cluterm_send(term, buffer, n);
    strcpy(term->mouse_report.previous_report, buffer);
}

static inline bool mouse_button_report(Cluterm *term, const ClutermMouse *mouse)
{
    if (!IS_SET_ANY(term->mouse_report.event,
                    EVENT_BUTTON | EVENT_DRAG | EVENT_ALL))
        return false;

    int button = IS_SET(mouse->button, CLUTERM_MOUSE_LEFT)     ? 0
                 : IS_SET(mouse->button, CLUTERM_MOUSE_MIDDLE) ? 1
                 : IS_SET(mouse->button, CLUTERM_MOUSE_RIGHT)  ? 2
                                                               : -1;
    if (button == -1)
        return true;
    report(term, with_mods(button, mouse->mod), mouse);

    return true;
}

static inline bool mouse_button_select(Cluterm *term, const ClutermMouse *mouse)
{
    if (!mouse->pressed)
        return false;

    switch (1) {
    case 1: selection_start(term, mouse->gridy, mouse->gridx); break;
    case 2: selection_word(term, mouse->gridy, mouse->gridx); break;
    case 3: selection_line(term, mouse->gridy); break;
    }
    return true;
}

bool handle_mouse_button(Cluterm *term, const ClutermMouse *mouse)
{
    bool handled = mouse_button_report(term, mouse);
    if (!handled)
        handled = mouse_button_select(term, mouse);
    return handled;
}

static inline bool mouse_wheel_report(Cluterm *term, const ClutermMouse *mouse)
{
    if (!IS_SET_ANY(term->mouse_report.event,
                    EVENT_BUTTON | EVENT_DRAG | EVENT_ALL))
        return false;
    int dy = mouse->wheely, dx = mouse->wheelx, mods = with_mods(0, mouse->mod);
    for (; dy > 0; --dy)
        report(term, 64 | mods, mouse);
    for (; dy < 0; ++dy)
        report(term, 65 | mods, mouse);
    for (; dx < 0; ++dx)
        report(term, 66 | mods, mouse);
    for (; dx > 0; --dx)
        report(term, 67 | mods, mouse);
    return true;
}

static inline bool mouse_wheel_scroll_mode(Cluterm *term,
                                           const ClutermMouse *mouse)
{
    if (!IS_SET(term->mode, MODE_ALT_BUFFER | MODE_ALT_SCROLL))
        return false;
    int dy = mouse->wheely, dx = mouse->wheelx;
    for (; dy > 0; --dy)
        send_arrow_up(term, 0);
    for (; dy < 0; ++dy)
        send_arrow_down(term, 0);
    for (; dx > 0; --dx)
        send_arrow_right(term, 0);
    for (; dx < 0; ++dx)
        send_arrow_left(term, 0);
    return true;
}

static inline bool mouse_wheel_scroll(Cluterm *term, const ClutermMouse *mouse)
{
    if (IS_SET_ANY(mouse->mod,
                   CLUTERM_MOD_ALT | CLUTERM_MOD_CTRL | CLUTERM_MOD_SHIFT))
        return false;
    ClutermBuffer *b  = active_buffer(term);
    int histsize      = CLAMP(b->last_row - b->rows, 0, b->history);
    b->scroll_offset  = CLAMP(b->scroll_offset + mouse->wheely, 0, histsize);
    term->render_flag = 1;
    dirty_buffer(b);
    return true;
}

bool handle_mouse_wheel(Cluterm *term, const ClutermMouse *mouse)
{
    bool handled = mouse_wheel_report(term, mouse);
    if (!handled)
        handled = mouse_wheel_scroll_mode(term, mouse);
    if (!handled)
        handled = mouse_wheel_scroll(term, mouse);
    return handled;
}

static inline bool mouse_motion_report(Cluterm *term, const ClutermMouse *mouse)
{
    if (!IS_SET_ANY(term->mouse_report.event, EVENT_DRAG | EVENT_ALL))
        return false;

    int button = 0;
    if (IS_SET(mouse->button, CLUTERM_MOUSE_LEFT))
        button = 32;
    else if (IS_SET(mouse->button, CLUTERM_MOUSE_MIDDLE))
        button = 33;
    else if (IS_SET(mouse->button, CLUTERM_MOUSE_RIGHT))
        button = 34;

    if (button == 0) {
        if (!IS_SET(term->mouse_report.event, EVENT_ALL))
            return true;
        button = 35;
    }

    report(term, with_mods(button, mouse->mod), mouse);

    return true;
}

static inline bool mouse_motion_select(Cluterm *term, const ClutermMouse *mouse)
{
    if (mouse->pressed) {
        selection_extend(term, mouse->gridy, mouse->gridx);
        return true;
    }
    return false;
}

bool handle_mouse_motion(Cluterm *term, const ClutermMouse *mouse)
{
    bool handled = mouse_motion_report(term, mouse);
    if (!handled)
        handled = mouse_motion_select(term, mouse);
    return handled;
}
