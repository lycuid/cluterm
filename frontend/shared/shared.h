#ifndef __SHARED_H__
#define __SHARED_H__

#define die(code, ...)                                                         \
    do {                                                                       \
        printf(__VA_ARGS__);                                                   \
        exit(code);                                                            \
    } while (0)

#endif // __SHARED_H__
