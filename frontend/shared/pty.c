#include "pty.h"
#include <cluterm/debug.h>
#include <err.h>
#include <errno.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define _assert(expr, msg)                                                     \
    do {                                                                       \
        if ((expr)) {                                                          \
            error("%s: %s\n", msg, strerror(errno));                           \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

#define try(expr, msg) _assert((expr) == -1, msg)

void pty_open(Pty *pty)
{
    try((pty->ptmx = posix_openpt(O_RDWR)), "openpt()");
    try(grantpt(pty->ptmx), "grantpt()");
    try(unlockpt(pty->ptmx), "unlockpt()"); // ioctl: TIOCSPTLCK
    fcntl(pty->ptmx, F_SETFL, fcntl(pty->ptmx, F_GETFL) | O_NONBLOCK);
}

static inline char **resolve_shell(char **shell)
{
    if (!(*shell = getenv("SHELL")) || !**shell) {
        struct passwd *pw = getpwuid(getuid());
        *shell = pw && pw->pw_shell && *pw->pw_shell ? pw->pw_shell : "/bin/sh";
    }
    return shell;
}

void pty_spawn(Pty *pty, char *const *cmd)
{
    const char *pts_path = ptsname(pty->ptmx);
    _assert(!pts_path, "ptsname()"); // ioctl: TIOCGPTN
    debug_1("pts_path: '%s'.\n", pts_path);

    try((pty->shell = fork()), "fork()");
    if (pty->shell)
        return;

    int pts;
    try((pts = open(pts_path, O_RDWR, 0)), "pts open");

    debug_1("child executed!.\n");
    try(setsid(), "setsid()");

    int slave;
    try((slave = fcntl(pts, F_DUPFD_CLOEXEC, 3)), "fcntl(F_DUPFD_CLOEXEC)");
    close(pts);
    close(pty->ptmx);

    try(ioctl(slave, TIOCSCTTY, 0), "ioctl(TIOCSCTTY)");

    char *shell[2] = {0};
    if (!cmd || !*cmd)
        cmd = resolve_shell(shell);
    info("starting shell program: '%s'.\n", cmd[0]);

    try(dup2(slave, STDIN_FILENO), "dup2(stdin)");
    try(dup2(slave, STDOUT_FILENO), "dup2(stdout)");
    try(dup2(slave, STDERR_FILENO), "dup2(stderr)");
    setenv("TERM", "xterm-256color", 1);

    try(execvp(cmd[0], cmd), "execvp()");
}

void pty_resize(Pty *pty, int rows, int cols)
{
    const struct winsize sz = {.ws_row = rows, .ws_col = cols};

    __attribute__((unused)) int res_master = ioctl(pty->ptmx, TIOCSWINSZ, &sz),
                                res_slave  = kill(pty->shell, SIGWINCH);

    debug_1("resize: master(%d) slave(%d).\n", res_master, res_slave);
    debug_1("pty resized to %dx%d.\n", cols, rows);
}

// assuming this is called with the intent of either killing the shell or
// reaping the dead one.
void pty_cleanup(Pty *pty)
{
    int wait_flags = WNOHANG;
    while (true) {
        switch (waitpid(pty->shell, 0, wait_flags)) {
        case -1: {
            switch (errno) {
            // The process specified by pid does not exist or is not a child of
            // the calling process (in this case it might be already dead).
            case ECHILD: goto done;
            default: _assert(errno != EINTR, "waitpid(shell)");
            }
        } break;

        // indicates that the child is still running.
        case 0: {
            if (kill(pty->shell, SIGHUP) == -1)
                _assert(errno != ESRCH, "kill(shell)");
            // switch to blocking wait, which also guarantees that this
            // case-block will only run once, at most.
            wait_flags &= ~WNOHANG;
        } break;

        // this indicates that our shell was repead successfully, as we are
        // specifically waiting on the shell's pid.
        default: goto done;
        }
    }

done:
    try(close(pty->ptmx), "close(ptmx)");
    info("shell cleanup successful.\n");
}
