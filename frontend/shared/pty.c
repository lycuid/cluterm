#include "pty.h"
#include <cluterm/debug.h>
#include <err.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define ASSERT(expr, ...)                                                      \
    do {                                                                       \
        if ((expr))                                                            \
            err(1, __VA_ARGS__);                                               \
    } while (0)

#define TRY(expr, msg) ASSERT((expr) == -1, "%s", msg);

void pty_open(pty_t *pty)
{
    TRY((pty->ptmx = posix_openpt(O_RDWR)), "openpt()");
    TRY(grantpt(pty->ptmx), "grantpt()");
    TRY(unlockpt(pty->ptmx), "unlockpt()"); // ioctl: TIOCSPTLCK
    fcntl(pty->ptmx, F_SETFL, fcntl(pty->ptmx, F_GETFL) | O_NONBLOCK);
}

static inline char **resolve_shell(char **shell)
{
    *shell = getenv("SHELL");
    if (!*shell) {
        struct passwd *pw = getpwuid(getuid());
        *shell            = strlen(pw->pw_shell) > 0 ? pw->pw_shell : "/bin/sh";
    }
    return shell;
}

void pty_spawn(pty_t *pty, char *const *cmd)
{
    const char *pts_path = ptsname(pty->ptmx);
    ASSERT(!pts_path, "ptsname()"); // ioctl: TIOCGPTN
    debug_1("pts_path: '%s'.\n", pts_path);

    TRY((pty->shell = fork()), "fork()");
    if (pty->shell)
        return;

    int pts;
    TRY((pts = open(pts_path, O_RDWR, 0)), "pts open");

    debug_1("child executed!.\n");
    TRY(setsid(), "setsid()");

    int slave;
    TRY((slave = fcntl(pts, F_DUPFD_CLOEXEC, 3)), "fcntl(F_DUPFD_CLOEXEC)");
    close(pts);
    close(pty->ptmx);

    TRY(ioctl(slave, TIOCSCTTY, 0), "ioctl(TIOCSCTTY)");
    TRY(dup2(slave, STDIN_FILENO), "dup2(stdin)");
    TRY(dup2(slave, STDOUT_FILENO), "dup2(stdout)");
    TRY(dup2(slave, STDERR_FILENO), "dup2(stderr)");
    setenv("TERM", "xterm-256color", 1);

    char *shell[2] = {0};
    if (!cmd || !*cmd)
        cmd = resolve_shell(shell);
    TRY(execvp(cmd[0], cmd), "execvp()");
}

void pty_resize(pty_t *pty, int rows, int cols)
{
    const struct winsize size = {.ws_row = rows, .ws_col = cols};
    debug_var int res_master  = ioctl(pty->ptmx, TIOCSWINSZ, &size);
    debug_var int res_slave   = kill(pty->shell, SIGWINCH);

    debug_1("resize: master(%d) slave(%d).\n", res_master, res_slave);
    debug_1("pty resized to %dx%d.\n", cols, rows);
}

void pty_destroy(pty_t *pty)
{
    close(pty->ptmx);
    kill(pty->shell, SIGHUP);
    waitpid(pty->shell, NULL, 0);
}
