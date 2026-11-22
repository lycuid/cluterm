#define _POSIX_C_SOURCE 200809l
#include "main.h"
#include "glyph_cache.h"
#include "keymapping.h"
#include <SDL2/SDL.h>
#include <args.h>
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

static GFX_Context ctx;
const GFX_Context *gfx = &ctx; // exported as a global const ptr.

static pty_t pty           = {0};
static Cluterm *term       = NULL;
static SDL_mutex *vt_mutex = NULL;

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
}

void signal_child(__attribute__((unused)) int _)
{
    pid_t pid;
    while ((pid = waitpid(-1, NULL, WNOHANG)) > 0) {
        if (pid == pty.shell)
            quit();
    }
}

void signal_quit(__attribute__((unused)) int sig) { quit(); }

static inline void *tryp(void *res)
{
    if (!res)
        die(1, "%s\n", SDL_GetError());
    return res;
}

static inline int tryn(int res)
{
    if (res < 0)
        die(1, "%s\n", SDL_GetError());
    return res;
}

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

static inline void rebuild_gfx(void)
{
    Dpi dpi;
    SDL_GetDisplayDPI(0, &dpi.d, &dpi.h, &dpi.v);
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

    Dpi dpi;
    SDL_GetDisplayDPI(0, &dpi.d, &dpi.h, &dpi.v);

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
    tryn(SDL_Init(SDL_INIT_VIDEO));
    tryn(TTF_Init());

    load_fonts();
    calculate_font_metrics();

    SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");

    ctx.window = tryp(SDL_CreateWindow(
        ctx.config->title, 0, 0,
        ctx.f_width * ctx.config->cols + ctx.config->padding.left +
            ctx.config->padding.right,
        ctx.f_height * ctx.config->rows + ctx.config->padding.top +
            ctx.config->padding.bottom,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE));
    ctx.renderer =
        tryp(SDL_CreateRenderer(ctx.window, -1, SDL_RENDERER_ACCELERATED));

    int rows = ctx.config->rows, cols = ctx.config->cols;

    gcache_init();
    resize(rows, cols);

    SDL_StartTextInput();
}

static inline void render(void)
{
    ClutermSnapshot *snap = &ctx.frame.snapshot;
    bool fresh            = fresh_render();

    guard(vt_mutex) { cluterm_snapshot(term, snap); }
    frame_canvas_update(&ctx.frame, fresh);

    SDL_SetRenderDrawColor(ctx.renderer, UNPACK(snap->theme.bg), 0);
    SDL_RenderClear(ctx.renderer);
    SDL_RenderCopy(ctx.renderer, ctx.frame.canvas.texture,
                   &(SDL_Rect){.x = 0,
                               .y = 0,
                               .w = ctx.frame.canvas.dispw,
                               .h = ctx.frame.canvas.disph},
                   &(SDL_Rect){.x = ctx.config->padding.left,
                               .y = ctx.config->padding.top,
                               .w = ctx.frame.canvas.dispw,
                               .h = ctx.frame.canvas.disph});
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

static inline void handle_keybindings(const SDL_KeyboardEvent *key)
{
    char *input = strdup(SDL_GetKeyName(key->keysym.sym));
    switch (get_keybinding_action(input)) {
    case ACTION_TEXT_PASTE: {
        char *text = SDL_GetClipboardText();
        if (text) {
            guard(vt_mutex) { cluterm_paste(term, text); }
            SDL_free(text);
        }
    } break;
    case ACTION_TEXT_COPY: {
        /* char *text = selection_get_text(); */
        /* if (text) { */
        /*     SDL_SetClipboardText(text); */
        /*     free(text); */
        /* } */
        /* selection_clear(); */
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
    case ACTION_NONE: break;
    }
}

int main(int argc, char *const *argv)
{
    signal(SIGCHLD, signal_child);
    signal(SIGTERM, signal_quit);

    ClutermConfig cfg = {0};
    char *const *cmd  = args_parse(argc, argv, &cfg);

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

    char *shell[2] = {0};
    if (!cmd || !*cmd) {
        if (!(*shell = getenv("SHELL")))
            *shell = "/bin/sh";
        cmd = shell;
    }
    pty_spawn(&pty, cmd);

    struct {
        uint64_t last;
        unsigned int rows, cols, pending : 1;
    } resz = {0};

    vt_mutex           = SDL_CreateMutex();
    SDL_Thread *thread = SDL_CreateThread(pty_reader, NAME ":ptyread", NULL);

    ClutermMouse mouse;
    for (SDL_Event e; is_running();) {

        if (frame_tick(&ctx.frame))
            request_render(0);

        if (resz.pending && since(&resz.last, FPS(2))) {
            resz.pending = 0;
            resize(resz.rows, resz.cols);
        }

        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: quit(); break;

            case SDL_WINDOWEVENT: {
                SDL_WindowEvent *win = &e.window;
                switch (win->event) {
                case SDL_WINDOWEVENT_EXPOSED: request_render(1); break;
                case SDL_WINDOWEVENT_CLOSE: quit(); break;

                case SDL_WINDOWEVENT_SIZE_CHANGED: {
                    resz.rows    = MAX((win->data2 - ctx.config->padding.top -
                                     ctx.config->padding.bottom) /
                                           ctx.f_height,
                                       10),
                    resz.cols    = MAX((win->data1 - ctx.config->padding.left -
                                     ctx.config->padding.right) /
                                           ctx.f_width,
                                       10);
                    resz.pending = 1;
                } break;
                }
            } break;

            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP: {
                get_mouse_button(&mouse, &e.button);
                guard(vt_mutex) { cluterm_mouse_button(term, &mouse); }
            } break;
            case SDL_MOUSEWHEEL: {
                get_mouse_wheel(&mouse, &e.wheel);
                guard(vt_mutex) { cluterm_mouse_wheel(term, &mouse); }
            } break;
            case SDL_MOUSEMOTION: {
                get_mouse_motion(&mouse, &e.motion);
                guard(vt_mutex) { cluterm_mouse_motion(term, &mouse); }
            } break;

            case SDL_TEXTINPUT: {
                size_t len = strlen(e.text.text);
                if (len && get_keybinding_action(e.text.text) == ACTION_NONE) {
                    guard(vt_mutex)
                    {
                        cluterm_textinput(term, e.text.text, len);
                    }
                }
            } break;

            case SDL_KEYDOWN: {
                ClutermKeyCode code = get_mapped_keycode(e.key.keysym.sym);
                bool handled        = false;
                if (code != CLUTERM_KEYCODE_UNKNOWN) {
                    guard(vt_mutex)
                    {
                        ClutermKey key = {
                            .code = code,
                            .mod  = get_mapped_mod(e.key.keysym.mod),
                        };
                        handled = cluterm_keyinput(term, &key);
                    }
                }
                if (!handled)
                    handle_keybindings(&e.key);
            } break;

            default: break;
            }
        }

        bool frame_ready = false;
        guard(vt_mutex) { frame_ready = cluterm_frame_ready(term); }

        if (should_render() || frame_ready)
            render();

        SDL_Delay(FPS(1000));
    }

    SDL_WaitThread(thread, NULL);

    pty_destroy(&pty);
    cluterm_destroy(term);
    {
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
        debug_1("SDL cleanup: Done!.\n");
    }
    return 0;
}
