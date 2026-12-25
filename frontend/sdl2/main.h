#ifndef __SDL2__MAIN_H__
#define __SDL2__MAIN_H__

#include "frame.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <cluterm.h>
#include <stdbool.h>

#define sdl_die(...) die(1, "%s\n", SDL_GetError())

typedef struct GFX_Context {
    SDL_Window *window;
    SDL_Renderer *renderer;
    TTF_Font *fonts[4];

    struct {
        uint64_t last;
        unsigned int rows, cols, pending : 1;
    } resz;

    int f_width, f_height, f_zoom;

    const ClutermConfig *config;
    Frame frame;
} GFX_Context;

extern const GFX_Context *gfx;

#endif
