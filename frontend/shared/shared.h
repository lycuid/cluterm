#ifndef __SHARED_H__
#define __SHARED_H__

#include <unistd.h>

#define die(code, ...)                                                         \
    do {                                                                       \
        fflush(stdout);                                                        \
        fprintf(stderr, "exit(%d): ", code);                                   \
        fprintf(stderr, __VA_ARGS__);                                          \
        fflush(stderr);                                                        \
        exit(code);                                                            \
    } while (0)

#endif // __SHARED_H__
