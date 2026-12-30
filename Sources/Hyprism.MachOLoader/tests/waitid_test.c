// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Runs on the phone: children that run, end, and are killed, seen through the waitid shim with the
// options .NET passes (WEXITED | WNOHANG | WNOWAIT in Darwin's values).

#include "../src/process.c"
#include <assert.h>
#include <stdio.h>

void macho_sigset_from_apple(uint32_t apple, sigset_t *host) { (void)apple; sigemptyset(host); }
void macho_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }
int errno_to_apple(int host) { return host; }
int sig_to_apple(int host) { return host == SIGBUS ? 10 : host; }

static void until_ready(struct apple_siginfo *info)
{
    for (int i = 0; i < 200; i++) {
        assert(apple_waitid(P_ALL, 0, info, 0x25) == 0);
        if (info->pid)
            return;
        usleep(10000);
    }
}

int main(void)
{
    struct apple_siginfo info;
    assert(apple_waitid(P_ALL, 0, &info, 0x25) == -1 && errno == ECHILD);

    pid_t child = fork();
    if (!child) {
        usleep(200000);
        _exit(7);
    }
    memset(&info, 0xff, sizeof info);
    assert(apple_waitid(P_ALL, 0, &info, 0x25) == 0 && info.pid == 0); // still running
    until_ready(&info);
    assert(info.pid == child && info.code == CLD_EXITED && info.status == 7 && info.signo == 20);
    assert(apple_waitid(P_PID, child, &info, 0x25) == 0 && info.pid == child); // WNOWAIT left it there
    assert(waitpid(child, NULL, 0) == child);

    child = fork();
    if (!child)
        for (;;)
            pause();
    kill(child, SIGBUS);
    until_ready(&info);
    assert(info.pid == child && info.code != CLD_EXITED && info.status == 10);
    assert(waitpid(child, NULL, 0) == child);
    puts("waitid ok");
    return 0;
}
