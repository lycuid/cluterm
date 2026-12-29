#include "main.h"
#include "glyph_cache.h"
#include "keymapping.h"
#include <SDL2/SDL.h>
#include <cliargs.h>
#include <cluterm.h>
#include <cluterm/debug.h>
#include <fontconfig/fontconfig.h>
#include <fontutil.h>
#include <pty.h>
#include <shared.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/wait.h>
#include <time.h>

static GFX_Context ctx = {0};
const GFX_Context *gfx = &ctx; // exported as a global const ptr.

static Pty pty             = {0};
static Cluterm *term       = NULL;
static SDL_mutex *vt_mutex = NULL;

#define DEFAULT_DPI 92

#define guard(mutex)                                                           \
    for (int i = (SDL_LockMutex(mutex), 1); i; i = (SDL_UnlockMutex(mutex), 0))

#define IS_ASCII(val) (val < 0x7f)

static atomic_bool         //
    running           = 1, //
    render_request    = 0, //
    full_frame_render = 0;

#define is_running() atomic_load_explicit(&running, memory_order_relaxed)
#define quit()       atomic_store_explicit(&running, 0, memory_order_relaxed)

#define should_render()                                                        \
    atomic_exchange_explicit(&render_request, 0, memory_order_acquire)
#define fresh_render()                                                         \
    atomic_exchange_explicit(&full_frame_render, 0, memory_order_relaxed)

static inline void get_mouse_button(ClutermMouse *mouse,
                                    const SDL_MouseButtonEvent *button)
{
    memset(mouse, 0, sizeof(ClutermMouse));
    mouse->button  = button->button == SDL_BUTTON_LEFT ? CLUTERM_MOUSE_LEFT
                     : button->button == SDL_BUTTON_MIDDLE ? CLUTERM_MOUSE_MIDDLE
                     : button->button == SDL_BUTTON_RIGHT ? CLUTERM_MOUSE_RIGHT
                                                          : 0;
    int y          = button->y - ctx.config->padding.top,
        x          = button->x - ctx.config->padding.left;
    mouse->y       = y;
    mouse->x       = x;
    mouse->gridy   = y / ctx.f_height;
    mouse->gridx   = x / ctx.f_width;
    mouse->pressed = button->state == SDL_PRESSED;
    mouse->mod     = get_mapped_mod(SDL_GetModState());
}

static inline void get_mouse_wheel(ClutermMouse *mouse,
                                   const SDL_MouseWheelEvent *wheel)
{
    memset(mouse, 0, sizeof(ClutermMouse));
    int y          = wheel->mouseY - ctx.config->padding.top,
        x          = wheel->mouseX - ctx.config->padding.left;
    mouse->y       = y;
    mouse->x       = x;
    mouse->gridy   = y / ctx.f_height;
    mouse->gridx   = x / ctx.f_width;
    mouse->wheely  = wheel->y;
    mouse->wheelx  = wheel->x;
    mouse->pressed = true;
    mouse->mod     = get_mapped_mod(SDL_GetModState());
}

static inline void get_mouse_motion(ClutermMouse *mouse,
                                    const SDL_MouseMotionEvent *motion)
{
    memset(mouse, 0, sizeof(ClutermMouse));
    if (IS_SET(motion->state, SDL_BUTTON_LMASK))
        SET(mouse->button, CLUTERM_MOUSE_LEFT);
    if (IS_SET(motion->state, SDL_BUTTON_MMASK))
        SET(mouse->button, CLUTERM_MOUSE_MIDDLE);
    if (IS_SET(motion->state, SDL_BUTTON_RMASK))
        SET(mouse->button, CLUTERM_MOUSE_RIGHT);

    int y          = motion->y - ctx.config->padding.top,
        x          = motion->x - ctx.config->padding.left;
    mouse->y       = y;
    mouse->x       = x;
    mouse->gridy   = y / ctx.f_height;
    mouse->gridx   = x / ctx.f_width;
    mouse->pressed = mouse->button > 0;
    mouse->mod     = get_mapped_mod(SDL_GetModState());
}

void signal_child(__attribute__((unused)) int _)
{
    pid_t pid;
    // signals can coalesce, which forces us to have a looped wait, rather than
    // single wait per signal.
    while ((pid = waitpid(-1, NULL, WNOHANG)) > 0)
        if (pid == pty.shell)
            quit();
}

void signal_quit(__attribute__((unused)) int sig) { quit(); }

void request_render(bool fresh)
{
    if (fresh)
        atomic_store_explicit(&full_frame_render, 1, memory_order_relaxed);
    atomic_store_explicit(&render_request, 1, memory_order_release);
}

static inline void destroy_fonts(void)
{
    for (size_t i = 0; i < LENGTH(ctx.fonts); ++i)
        if (ctx.fonts[i])
            TTF_CloseFont(ctx.fonts[i]);
}

static inline void calculate_font_metrics(void)
{
    TTF_SizeText(ctx.fonts[FontBold], "M", &ctx.f_width, NULL);
    ctx.f_height = TTF_FontLineSkip(ctx.fonts[FontBold]);
}

static inline void resize(int rows, int cols)
{
    guard(vt_mutex) { cluterm_resize(term, rows, cols); }
    pty_resize(&pty, rows, cols);
    frame_resize(&ctx.frame, rows, cols);
    gcache_resize(rows, cols);
    request_render(1);
}

static inline void load_dpi(Dpi *dpi)
{
    int display = 0;
    if (ctx.window) {
        display = SDL_GetWindowDisplayIndex(ctx.window);
        if (display == -1) {
            error("display error: %s (defaulting to 0).\n", SDL_GetError());
            display = 0;
        }
    }

    if (SDL_GetDisplayDPI(display, &dpi->d, &dpi->h, &dpi->v) != 0) {
        error("dpi error for display(%d): %s (defaulting to %d).\n", display,
              SDL_GetError(), DEFAULT_DPI);
        dpi->h = DEFAULT_DPI, dpi->v = DEFAULT_DPI, dpi->d = DEFAULT_DPI;
    }
}

static inline void rebuild_gfx(void)
{
    Dpi dpi = {0};
    load_dpi(&dpi);

    unsigned int hdpi = lroundf(dpi.h), vdpi = lroundf(dpi.v);

    int size = ctx.config->font_size + ctx.f_zoom;
    TTF_SetFontSizeDPI(ctx.fonts[FontRegular], size, hdpi, vdpi);
    TTF_SetFontSizeDPI(ctx.fonts[FontBold], size, hdpi, vdpi);
    TTF_SetFontSizeDPI(ctx.fonts[FontItalic], size, hdpi, vdpi);
    TTF_SetFontSizeDPI(ctx.fonts[FontBoldItalic], size, hdpi, vdpi);
    calculate_font_metrics();
    gcache_destroy();
    gcache_init();

    int w, h;
    SDL_GetWindowSize(ctx.window, &w, &h);
    w -= ctx.config->padding.left + ctx.config->padding.right;
    h -= ctx.config->padding.top + ctx.config->padding.bottom;
    int cols = w / ctx.f_width, rows = h / ctx.f_height;
    resize(rows, cols);
}

static inline void set_window_title(const char *title)
{
    if (strlen(title))
        SDL_SetWindowTitle(ctx.window, title);
}

static inline ssize_t send(const char *buffer, size_t len)
{
    frame_activity(&ctx.frame);
    return pty_write(&pty, buffer, len);
}

static inline void load_fonts(void)
{
    FontUtil futil = {0};
    futil_init(&futil);

    int size           = ctx.config->font_size;
    const char *family = ctx.config->font_family;

    Dpi dpi = {0};
    load_dpi(&dpi);

    info("loading font '%s' (%d).\n", ctx.config->font_family,
         ctx.config->font_size);
    char *file = NULL;
    if ((file = futil_filepath(&futil, &dpi, family, "Regular", &size))) {
        ctx.fonts[FontRegular] = TTF_OpenFontDPI(file, size, dpi.h, dpi.v);
        free(file), size = ctx.config->font_size;
    }
    if ((file = futil_filepath(&futil, &dpi, family, "Bold", &size))) {
        ctx.fonts[FontBold] = TTF_OpenFontDPI(file, size, dpi.h, dpi.v);
        free(file), size = ctx.config->font_size;
    }
    if ((file = futil_filepath(&futil, &dpi, family, "Italic", &size))) {
        ctx.fonts[FontItalic] = TTF_OpenFontDPI(file, size, dpi.h, dpi.v);
        free(file), size = ctx.config->font_size;
    }
    if ((file = futil_filepath(&futil, &dpi, family, "BoldItalic", &size))) {
        ctx.fonts[FontBoldItalic] = TTF_OpenFontDPI(file, size, dpi.h, dpi.v);
        free(file), size = ctx.config->font_size;
    }

    futil_destroy(&futil);
}

static inline void sdl_init(void)
{
    if (SDL_Init(SDL_INIT_VIDEO) < 0)
        sdl_die();
    if (TTF_Init() < 0)
        sdl_die();

    // need to load fonts, before spawning the window, to calculate grid size
    // (which depends on font's average height/width) for the screen.
    load_fonts();
    calculate_font_metrics();

    ctx.window = SDL_CreateWindow(
        ctx.config->title, 0, 0,
        ctx.f_width * ctx.config->cols + ctx.config->padding.left +
            ctx.config->padding.right,
        ctx.f_height * ctx.config->rows + ctx.config->padding.top +
            ctx.config->padding.bottom,
        SDL_WINDOW_RESIZABLE);
    if (!ctx.window)
        sdl_die();

    ctx.renderer = SDL_CreateRenderer(ctx.window, -1, SDL_RENDERER_ACCELERATED);
    if (!ctx.renderer)
        sdl_die();

    int rows = ctx.config->rows, cols = ctx.config->cols;

    gcache_init();
    resize(rows, cols);

    SDL_StartTextInput();
}

static inline void render(void)
{
    ClutermSnapshot *snap = &ctx.frame.snapshot;
    bool fresh            = fresh_render();

    bool snapshot_received = true;
    guard(vt_mutex) { snapshot_received = cluterm_snapshot(term, snap); }
    if (!snapshot_received)
        return;

    frame_canvas_update(&ctx.frame, fresh);

    SDL_SetRenderDrawColor(ctx.renderer, UNPACK(snap->theme.bg), 0);
    SDL_RenderClear(ctx.renderer);
    SDL_RenderCopy(ctx.renderer, ctx.frame.canvas.texture, NULL,
                   &(SDL_Rect){.x = ctx.config->padding.left,
                               .y = ctx.config->padding.top,
                               .w = ctx.frame.canvas.width,
                               .h = ctx.frame.canvas.height});
    SDL_RenderPresent(ctx.renderer);
}

int pty_reader(__attribute__((unused)) void *arg)
{
    uint8_t stream[4096] = {0};
    ssize_t n            = 0;
    struct timespec ts   = {.tv_nsec = 1e6};

    while (is_running()) {
        if ((n = pty_read(&pty, stream, sizeof(stream))) > 0) {
            guard(vt_mutex) { cluterm_feed(term, stream, (size_t)n); }
            request_render(0);
        } else {
            nanosleep(&ts, &ts);
        }
    }
    return 0;
}

static inline bool handle_keybinding(const SDL_KeyboardEvent *key)
{
    bool handled = true;
    switch (get_keybinding_action(key->keysym.sym, key->keysym.mod)) {
    case ACTION_TEXT_PASTE: {
        char *text = SDL_GetClipboardText();
        if (text) {
            guard(vt_mutex) { cluterm_paste(term, text); }
            SDL_free(text);
        }
    } break;
    case ACTION_TEXT_COPY: {
        // char *text = selection_get_text();
        // if (text) {
        //     SDL_SetClipboardText(text);
        //     free(text);
        // }
        // selection_clear();
    } break;
    case ACTION_ZOOM_RESET: {
        if (ctx.f_zoom != 0) {
            ctx.f_zoom = 0;
            rebuild_gfx();
        }
    } break;
    case ACTION_ZOOM_IN: {
        ctx.f_zoom++;
        rebuild_gfx();
    } break;
    case ACTION_ZOOM_OUT: {
        ctx.f_zoom--;
        rebuild_gfx();
    } break;
    case ACTION_NONE: handled = false; break;
    }
    return handled;
}

static inline void handle_event_for_term_window(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_QUIT: quit(); break;

    case SDL_WINDOWEVENT: {
        const SDL_WindowEvent *win = &e->window;
        switch (win->event) {
        case SDL_WINDOWEVENT_EXPOSED: request_render(1); break;
        case SDL_WINDOWEVENT_CLOSE: quit(); break;

        case SDL_WINDOWEVENT_SIZE_CHANGED: {
            ctx.resz.rows    = MAX((win->data2 - ctx.config->padding.top -
                                 ctx.config->padding.bottom) /
                                       ctx.f_height,
                                   10),
            ctx.resz.cols    = MAX((win->data1 - ctx.config->padding.left -
                                 ctx.config->padding.right) /
                                       ctx.f_width,
                                   10);
            ctx.resz.pending = 1;
        } break;
        }
    } break;

    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: {
        ClutermMouse mouse;
        get_mouse_button(&mouse, &e->button);
        guard(vt_mutex) { (void)cluterm_mouse_button(term, &mouse); }
    } break;
    case SDL_MOUSEWHEEL: {
        ClutermMouse mouse;
        get_mouse_wheel(&mouse, &e->wheel);
        guard(vt_mutex) { (void)cluterm_mouse_wheel(term, &mouse); }
    } break;
    case SDL_MOUSEMOTION: {
        ClutermMouse mouse;
        get_mouse_motion(&mouse, &e->motion);
        guard(vt_mutex) { (void)cluterm_mouse_motion(term, &mouse); }
    } break;

    case SDL_TEXTINPUT: {
        const char *text = e->text.text;
        size_t len       = strlen(text);
        if (!len)
            break;
        if (get_keybinding_action(SDL_GetKeyFromName(text),
                                  SDL_GetModState()) != ACTION_NONE)
            break;
        guard(vt_mutex) { (void)cluterm_textinput(term, text, len); }
    } break;

    case SDL_KEYDOWN: {
        if (!handle_keybinding(&e->key)) {
            ClutermKeyCode code = get_mapped_keycode(e->key.keysym.sym);
            if (code != CLUTERM_KEYCODE_UNKNOWN) {
                ClutermKey key = {
                    .code = code,
                    .mod  = get_mapped_mod(e->key.keysym.mod),
                };
                guard(vt_mutex) { (void)cluterm_keyinput(term, &key); }
            }
        }
    } break;

    default: break;
    }
}

// why the hell, do 'I' have to write this?
static inline Uint32 sdl_window_id(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_DROPBEGIN:    // fallthrough
    case SDL_DROPCOMPLETE: // fallthrough
    case SDL_DROPFILE:     // fallthrough
    case SDL_DROPTEXT: return e->drop.windowID;
    case SDL_KEYDOWN: // fallthrough
    case SDL_KEYUP: return e->key.windowID;
    case SDL_MOUSEBUTTONDOWN: // fallthrough
    case SDL_MOUSEBUTTONUP: return e->button.windowID;
    case SDL_MOUSEMOTION: return e->motion.windowID;
    case SDL_MOUSEWHEEL: return e->wheel.windowID;
    case SDL_TEXTEDITING: return e->edit.windowID;
    case SDL_TEXTINPUT: return e->text.windowID;
    case SDL_USEREVENT: return e->user.windowID;
    case SDL_WINDOWEVENT: return e->window.windowID;
    default: return 0;
    }

    switch (e->type) {
    case SDL_TEXTINPUT: return e->text.windowID;
    default: return 0; // no associated window
    }
}

int main(int argc, char *const *argv)
{
    signal(SIGCHLD, signal_child);
    signal(SIGTERM, signal_quit);

    ClutermConfig cfg = {0};
    char *const *cmd  = cliargs_parse(argc, argv, &cfg);

    ctx.config = &cfg;
    ctx.frame  = (Frame){0};

    pty_open(&pty);
    term                   = cluterm_init(ctx.config);
    ClutermActions actions = {
        .set_window_title = set_window_title,
        .send             = send,
    };
    cluterm_set_actions(term, actions);

    sdl_init();
    pty_spawn(&pty, cmd);

    vt_mutex           = SDL_CreateMutex();
    SDL_Thread *thread = SDL_CreateThread(pty_reader, NAME ":ptyread", NULL);

    Uint32 term_window_id = SDL_GetWindowID(ctx.window);

    for (SDL_Event e; is_running();) {

        if (frame_tick(&ctx.frame))
            request_render(0);

        if (ctx.resz.pending && since(&ctx.resz.last, FPS(2))) {
            ctx.resz.pending = 0;
            resize(ctx.resz.rows, ctx.resz.cols);
        }

        while (SDL_PollEvent(&e)) {
            if (sdl_window_id(&e) == term_window_id)
                handle_event_for_term_window(&e);
        }

        bool frame_ready = false;
        guard(vt_mutex) { frame_ready = cluterm_frame_ready(term); }

        if (should_render() || frame_ready)
            render();

        SDL_Delay(FPS(1000));
    }

    SDL_WaitThread(thread, NULL);

    pty_cleanup(&pty);
    cluterm_destroy(term);
    SDL_DestroyMutex(vt_mutex);
    frame_destroy(&ctx.frame);
    gcache_destroy();
    destroy_fonts();
    if (ctx.renderer)
        SDL_DestroyRenderer(ctx.renderer);
    if (ctx.window)
        SDL_DestroyWindow(ctx.window);
    TTF_Quit();
    SDL_StopTextInput();
    SDL_Quit();

    return 0;
}
