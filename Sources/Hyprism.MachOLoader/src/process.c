// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Darwin's posix_spawn, which .NET 11 starts processes with (the local world server).

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "macho.h"

#define APPLE_SPAWN_SETPGROUP 0x02
#define APPLE_SPAWN_SETSIGDEF 0x04
#define APPLE_SPAWN_SETSIGMASK 0x08
#define APPLE_SPAWN_SETSID 0x400
#define APPLE_SPAWN_CLOEXEC_DEFAULT 0x4000

void macho_sigset_from_apple(uint32_t apple, sigset_t *host); // signals.c
int sig_to_apple(int host);

// posix_spawnattr_t and posix_spawn_file_actions_t are pointers on Darwin.
struct spawn_attr {
    short flags;
    uint32_t default_signals, mask;
};

struct spawn_action {
    enum { SPAWN_DUP2, SPAWN_INHERIT, SPAWN_CHDIR } kind;
    int from, to;
    char *path;
};

struct spawn_actions {
    int count, capacity;
    struct spawn_action *list;
};

static int attr_init(struct spawn_attr **a) { return (*a = calloc(1, sizeof **a)) ? 0 : ENOMEM; }
static int attr_destroy(struct spawn_attr **a) { free(*a); *a = NULL; return 0; }
static int attr_setflags(struct spawn_attr **a, short flags) { (*a)->flags = flags; return 0; }
static int attr_setsigdefault(struct spawn_attr **a, const uint32_t *set) { (*a)->default_signals = *set; return 0; }
static int attr_setsigmask(struct spawn_attr **a, const uint32_t *set) { (*a)->mask = *set; return 0; }

static int actions_init(struct spawn_actions **a) { return (*a = calloc(1, sizeof **a)) ? 0 : ENOMEM; }

static int actions_destroy(struct spawn_actions **a)
{
    for (int i = 0; i < (*a)->count; i++)
        free((*a)->list[i].path);
    free((*a)->list);
    free(*a);
    *a = NULL;
    return 0;
}

static int actions_add(struct spawn_actions *a, struct spawn_action action)
{
    if (a->count == a->capacity) {
        int capacity = a->capacity ? a->capacity * 2 : 8;
        struct spawn_action *list = realloc(a->list, (size_t)capacity * sizeof *list);
        if (!list)
            return ENOMEM;
        a->list = list;
        a->capacity = capacity;
    }
    a->list[a->count++] = action;
    return 0;
}

static int actions_adddup2(struct spawn_actions **a, int from, int to)
{
    return actions_add(*a, (struct spawn_action){ .kind = SPAWN_DUP2, .from = from, .to = to });
}

static int actions_addinherit(struct spawn_actions **a, int fd)
{
    return actions_add(*a, (struct spawn_action){ .kind = SPAWN_INHERIT, .from = fd });
}

static int actions_addchdir(struct spawn_actions **a, const char *path)
{
    char *copy = strdup(path);
    return copy ? actions_add(*a, (struct spawn_action){ .kind = SPAWN_CHDIR, .path = copy }) : ENOMEM;
}

static int set_cloexec(int fd, int on)
{
    int flags = fcntl(fd, F_GETFD);
    return flags < 0 ? -1 : fcntl(fd, F_SETFD, on ? flags | FD_CLOEXEC : flags & ~FD_CLOEXEC);
}

static int apple_posix_spawn(pid_t *pid, const char *path, struct spawn_actions **actions, struct spawn_attr **attr,
                             char *const argv[], char *const envp[])
{
    const struct spawn_attr none = { 0 }, *a = attr && *attr ? *attr : &none;
    int report[2]; // carries the child's errno; closed by a successful exec
    if (pipe2(report, O_CLOEXEC) != 0)
        return errno_to_apple(errno);

    // No handler of this process may run in the child before exec.
    sigset_t all, before;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &before);
    pid_t child = fork();
    if (child == 0) {
        for (int sig = 1; sig < NSIG; sig++) {
            struct sigaction sa;
            if (sigaction(sig, NULL, &sa) == 0 && sa.sa_handler != SIG_DFL && sa.sa_handler != SIG_IGN) {
                memset(&sa, 0, sizeof sa);
                sigaction(sig, &sa, NULL);
            }
        }
        if (a->flags & APPLE_SPAWN_SETSIGDEF) {
            sigset_t defaults;
            macho_sigset_from_apple(a->default_signals, &defaults);
            struct sigaction sa = { .sa_handler = SIG_DFL };
            for (int sig = 1; sig < NSIG; sig++)
                if (sigismember(&defaults, sig) == 1)
                    sigaction(sig, &sa, NULL);
        }
        if (a->flags & APPLE_SPAWN_SETSID)
            setsid();
        else if (a->flags & APPLE_SPAWN_SETPGROUP)
            setpgid(0, 0);
        if (a->flags & APPLE_SPAWN_CLOEXEC_DEFAULT) {
            struct rlimit limit;
            int last = getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur < 65536 ? (int)limit.rlim_cur : 65536;
            for (int fd = 0; fd < last; fd++)
                set_cloexec(fd, 1);
        }
        int failed = 0;
        for (int i = 0; actions && *actions && i < (*actions)->count && !failed; i++) {
            const struct spawn_action *s = &(*actions)->list[i];
            if (s->kind == SPAWN_CHDIR)
                failed = chdir(s->path) != 0;
            else if (s->kind == SPAWN_INHERIT || s->from == s->to)
                failed = set_cloexec(s->from, 0) != 0;
            else
                failed = dup2(s->from, s->to) < 0;
        }
        if (!failed) {
            sigset_t mask = before;
            if (a->flags & APPLE_SPAWN_SETSIGMASK)
                macho_sigset_from_apple(a->mask, &mask);
            sigprocmask(SIG_SETMASK, &mask, NULL);
            execve(path, argv, envp);
        }
        int error = errno;
        (void)!write(report[1], &error, sizeof error);
        _exit(127);
    }
    int error = child < 0 ? errno : 0;
    pthread_sigmask(SIG_SETMASK, &before, NULL);
    close(report[1]);
    if (child > 0) {
        ssize_t n;
        while ((n = read(report[0], &error, sizeof error)) < 0 && errno == EINTR)
            ;
        if (n != sizeof error)
            error = 0;
        else
            waitpid(child, NULL, 0);
    }
    close(report[0]);
    macho_log("process", "%s: %s", path, error ? strerror(error) : "started");
    if (error)
        return errno_to_apple(error);
    if (pid)
        *pid = child;
    return 0;
}

// The start of Darwin's siginfo_t, which is 104 bytes long.
struct apple_siginfo {
    int signo, error, code;
    pid_t pid;
    uid_t uid;
    int status;
    char rest[80];
};
_Static_assert(sizeof(struct apple_siginfo) == 104, "Darwin siginfo_t");

// .NET learns that a child has ended only from this call. Without it the client took the closed world
// server for a running one, wrote to it on leaving a world, and died of the broken pipe.
static int apple_waitid(int type, id_t id, struct apple_siginfo *out, int options)
{
    // WNOHANG and WEXITED have the same value on both systems, and so have the types and si_code.
    int host = (options & 0x05) | (options & 0x08 ? WSTOPPED : 0) | (options & 0x10 ? WCONTINUED : 0) |
        (options & 0x20 ? WNOWAIT : 0);
    siginfo_t info;
    memset(&info, 0, sizeof info); // no child ready leaves si_pid at 0
    int rc = waitid((idtype_t)type, id, &info, host);
    if (rc == 0 && out) {
        memset(out, 0, sizeof *out);
        if (info.si_pid) {
            out->signo = 20; // SIGCHLD
            out->code = info.si_code;
            out->pid = info.si_pid;
            out->uid = info.si_uid;
            out->status = info.si_code == CLD_EXITED ? info.si_status : sig_to_apple(info.si_status);
        }
    }
    return rc;
}

const struct shim process_shims[] = {
    { "_waitid", (void *)apple_waitid },
    { "_waitid$NOCANCEL", (void *)apple_waitid },
    { "_posix_spawn", (void *)apple_posix_spawn },
    { "_posix_spawnattr_init", (void *)attr_init },
    { "_posix_spawnattr_destroy", (void *)attr_destroy },
    { "_posix_spawnattr_setflags", (void *)attr_setflags },
    { "_posix_spawnattr_setsigdefault", (void *)attr_setsigdefault },
    { "_posix_spawnattr_setsigmask", (void *)attr_setsigmask },
    { "_posix_spawn_file_actions_init", (void *)actions_init },
    { "_posix_spawn_file_actions_destroy", (void *)actions_destroy },
    { "_posix_spawn_file_actions_adddup2", (void *)actions_adddup2 },
    { "_posix_spawn_file_actions_addinherit_np", (void *)actions_addinherit },
    { "_posix_spawn_file_actions_addchdir_np", (void *)actions_addchdir },
};
const size_t process_shims_count = SHIM_COUNT(process_shims);
