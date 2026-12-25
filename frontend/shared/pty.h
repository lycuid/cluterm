#ifndef __SHARED__PTY_H__
#define __SHARED__PTY_H__

#include <sys/types.h>
#include <unistd.h>

typedef struct Pty {
    pid_t shell;
    int ptmx;
} Pty;

#define pty_read(pty, ...)  read((pty)->ptmx, __VA_ARGS__)
#define pty_write(pty, ...) write((pty)->ptmx, __VA_ARGS__)

void pty_open(Pty *);
void pty_spawn(Pty *, char *const *);
void pty_resize(Pty *, int, int);
void pty_cleanup(Pty *);

#endif // __SHARED__PTY_H__
