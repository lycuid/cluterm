#ifndef __INCLUDE__CLUTERM__DEBUG_H__
#define __INCLUDE__CLUTERM__DEBUG_H__

#include <stdbool.h>
#include <stdio.h>  // IWYU pragma: keep
#include <stdlib.h> // IWYU pragma: keep
#include <unistd.h>

#ifndef SINK
#define SINK stderr
#endif

extern int cluterm_internal__use_color;

#define cluterm_internal__log_prefix(type, color)                              \
    fprintf(SINK, "[");                                                        \
    if (cluterm_internal__use_color)                                           \
        fprintf(SINK, "\x1b[%sm", color);                                      \
    fprintf(SINK, "%s", type);                                                 \
    if (cluterm_internal__use_color)                                           \
        fprintf(SINK, "\x1b[m");                                               \
    fprintf(SINK, "] ");

#define cluterm_internal__log(type, color, ...)                                \
    do {                                                                       \
        cluterm_internal__log_prefix(type, color);                             \
        fprintf(SINK, __VA_ARGS__);                                            \
        fflush(SINK);                                                          \
    } while (0)

#define info(...)  cluterm_internal__log("INFO ", "36", __VA_ARGS__);
#define error(...) cluterm_internal__log("ERROR", "31", __VA_ARGS__);

#if defined(DEBUG_LVL) && DEBUG_LVL >= 0
#define debug(...) fprintf(SINK, __VA_ARGS__)

#define debug_0(...)                                                           \
    do {                                                                       \
        cluterm_internal__log_prefix("DEBUG", "33");                           \
        fprintf(SINK, "[%s:%d] ", __FILE_NAME__, __LINE__);                    \
        fprintf(SINK, __VA_ARGS__);                                            \
        fflush(SINK);                                                          \
    } while (0)
#else
#define debug(...)   ((void)0)
#define debug_0(...) ((void)0)
#endif

#if defined(DEBUG_LVL) && DEBUG_LVL >= 1
#define debug_1(...) debug_0(__VA_ARGS__)
#else
#define debug_1(...) ((void)0)
#endif

#if defined(DEBUG_LVL) && DEBUG_LVL >= 2
#define debug_2(...) debug_0(__VA_ARGS__)
#else
#define debug_2(...) ((void)0)
#endif

#if defined(DEBUG_LVL) && DEBUG_LVL >= 3
#define debug_3(...) debug_0(__VA_ARGS__)
#else
#define debug_3(...) ((void)0)
#endif

#if defined(DEBUG_LVL) && DEBUG_LVL >= 4
#define debug_4(...) debug_0(__VA_ARGS__)
#else
#define debug_4(...) ((void)0)
#endif

#if defined(DEBUG_LVL) && DEBUG_LVL >= 5
#define debug_5(...) debug_0(__VA_ARGS__)
#else
#define debug_5(...) ((void)0)
#endif

#endif
