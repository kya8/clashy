#pragma once
#include <errno.h>
#include <crt_externs.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/event.h>
#include <sys/wait.h>
#include <unistd.h>

namespace clashy {
// Runs in a separate, ordinary-account copy of Clashy. Process maps the
// XPC file handle to stdin. Only the core receives it as descriptor 3.
// Watch the app before spawning, so a crash cannot orphan the utun owner.
inline int run_tun_core(int parent, const char* binary, const char* directory, const char* config) {
    // The app can reap the whole group if this supervisor itself is killed.
    if (getpgrp() != getpid() && setpgid(0, 0) == -1) return 1;
    int events = kqueue();
    if (events == -1 || signal(SIGTERM, SIG_IGN) == SIG_ERR) return 1;
    auto watch = [&](uintptr_t id, int16_t filter, uint32_t flags) {
        struct kevent event;
        EV_SET(&event, id, filter, EV_ADD | EV_ONESHOT, flags, 0, nullptr);
        return kevent(events, &event, 1, nullptr, 0, nullptr) == 0;
    };
    if (!watch(parent, EVFILT_PROC, NOTE_EXIT) || parent != getppid() ||
        !watch(SIGTERM, EVFILT_SIGNAL, 0)) return 1;

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attrs;
    sigset_t defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGTERM);
    if (posix_spawn_file_actions_init(&actions) ||
        posix_spawn_file_actions_adddup2(&actions, STDIN_FILENO, 3) ||
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) ||
        posix_spawn_file_actions_addinherit_np(&actions, STDOUT_FILENO) ||
        posix_spawn_file_actions_addinherit_np(&actions, STDERR_FILENO) ||
        posix_spawnattr_init(&attrs) ||
        posix_spawnattr_setflags(&attrs, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGDEF) ||
        posix_spawnattr_setsigdefault(&attrs, &defaults)) return 1;

    const char* args[]{binary, "-d", directory, "-f", config, nullptr};
    pid_t child;
    int error = posix_spawn(&child, binary, &actions, &attrs, const_cast<char**>(args), *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attrs);
    close(STDIN_FILENO);
    if (error) return error;

    auto finished = [&](timespec const* timeout) {
        struct kevent event;
        int result;
        do { result = kevent(events, nullptr, 0, &event, 1, timeout); } while (result < 0 && errno == EINTR);
        return result == 1 && event.filter == EVFILT_PROC && event.ident == static_cast<uintptr_t>(child);
    };
    if (!watch(child, EVFILT_PROC, NOTE_EXIT) || !finished(nullptr)) {
        kill(child, SIGTERM);
        timespec timeout{1, 0};
        if (!finished(&timeout)) kill(child, SIGKILL);
    }
    int status;
    while (waitpid(child, &status, 0) == -1) {
        if (errno != EINTR) return 1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
}
