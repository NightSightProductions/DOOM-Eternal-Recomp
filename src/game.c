// DOOM Eternal settings for the game-agnostic runtime (see framework/runtime/game.h).
#include "game.h"
#include <sys/resource.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <execinfo.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/event.h>
#include <sys/wait.h>

// An app started from Finder gets 256 file descriptors. The game keeps its resource archives open and talks to its
// online services all session: out of descriptors every host name lookup fails at once ("hostname could not be
// found") and never recovers. Raised as far as the system allows, before anything else runs.
__attribute__((constructor)) static void raise_file_limit(void) {
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl)) return;
    rlim_t want = rl.rlim_max == RLIM_INFINITY || rl.rlim_max > 10240 ? 10240 : rl.rlim_max;
    if (rl.rlim_cur >= want) return;
    rlim_t was = rl.rlim_cur; rl.rlim_cur = want;
    if (!setrlimit(RLIMIT_NOFILE, &rl)) fprintf(stderr, "file descriptor limit raised from %llu to %llu\n", (unsigned long long)was, (unsigned long long)want);
}

void rt_log(const char *fmt, ...);
// How the process ended, for the log: the runtime's handler covers faults and abort(); these are the ends it does
// not see (a trap, a write to a closed pipe or socket, a signal from outside, exit() called by a library).
static void end_signal(int sig, siginfo_t *si, void *uc) {
    void *bt[48]; int n = backtrace(bt, 48);
    rt_log("[end] signal %d (code %d, from pid %d, address %p)\n", sig, si ? si->si_code : 0, si ? (int)si->si_pid : 0, si ? si->si_addr : NULL);
    backtrace_symbols_fd(bt, n, 2);
    extern FILE *rt_log_copy; if (rt_log_copy) backtrace_symbols_fd(bt, n, fileno(rt_log_copy));
    signal(sig, SIG_DFL); raise(sig);
}
static void end_exit(void) {
    void *bt[48]; int n = backtrace(bt, 48);
    rt_log("[end] exit() on this path:\n");
    backtrace_symbols_fd(bt, n, 2);
    extern FILE *rt_log_copy; if (rt_log_copy) backtrace_symbols_fd(bt, n, fileno(rt_log_copy));
}
__attribute__((constructor)) static void record_end(void) {
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = end_signal; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    int sigs[] = {SIGTRAP, SIGPIPE, SIGSYS, SIGTERM, SIGHUP, SIGINT, SIGQUIT, SIGXCPU, SIGXFSZ, SIGEMT, SIGALRM, SIGUSR1, SIGUSR2};
    for (unsigned i = 0; i < sizeof sigs / sizeof *sigs; i++) sigaction(sigs[i], &sa, NULL);
    atexit(end_exit);
    // An end nothing in the process can see (a kill): a small watcher process waits for this one and writes how it
    // ended to the log. (The boot re-executes the binary once in the same process: one watcher.)
    if (getenv("RT_END_WATCH")) return;
    setenv("RT_END_WATCH", "1", 1);
    pid_t game = getpid();
    if (fork() == 0) {
        int kq = kqueue(); struct kevent ev, out;
        EV_SET(&ev, game, EVFILT_PROC, EV_ADD, NOTE_EXIT | NOTE_EXITSTATUS, 0, NULL);
        if (kq < 0 || kevent(kq, &ev, 1, NULL, 0, NULL) < 0 || kevent(kq, NULL, 0, &out, 1, NULL) < 1) _exit(0);
        int st = (int)out.data; char path[1024], line[160];
        snprintf(path, sizeof path, "%s/Library/Logs/DOOMEternal-recomp.log", getenv("HOME") ? getenv("HOME") : "");
        int n = WIFSIGNALED(st) ? snprintf(line, sizeof line, "[end] the process was ended by signal %d%s\n", WTERMSIG(st), WCOREDUMP(st) ? " (core)" : "")
                                : snprintf(line, sizeof line, "[end] the process exited with status %d\n", WEXITSTATUS(st));
        int fd = open(path, O_WRONLY | O_APPEND);
        if (fd >= 0) { write(fd, line, (size_t)n); close(fd); }
        _exit(0);
    }
}

// RT_RN_COMPILE_SHADERS=1 (scripts/build.sh, on a build whose shaders are Metal source): compile them once, then
// exit, so the first launch does not wait for macOS to do it.
__attribute__((constructor)) static void compile_shaders_only(void) {
    if (!getenv("RT_RN_COMPILE_SHADERS")) return;
    extern int rn_compile_shaders(void) __attribute__((weak));   // (src/render: not in the Vulkan reference build)
    _exit(rn_compile_shaders ? rn_compile_shaders() : 0);
}

#ifdef DOOM_EDITION_GOG
// The GOG release (built with EDITION=gog, see the Makefile): the exe has no Steam in it at all. Its platform layer
// is GOG Galaxy (src/galaxy.c: offline, with the saved games in a local folder), and the player may not own the game
// on Steam, so nothing of the runtime's Steam layer applies: forced offline, which with offline_no_http below also
// keeps the game from its web services (they sign in with a Galaxy account).
__attribute__((constructor)) static void gog_offline(void) { setenv("DOOMETERNAL_STEAM_OFFLINE", "1", 0); }
#endif

// Controller rumble is off unless RT_HAPTICS=on: with a controller connected, the rumble's CoreHaptics player sends
// macOS's gamecontrollerd into a busy loop (about 190% CPU on two threads) that takes more of the game's frames the
// longer it runs. The pad itself works as before.
__attribute__((constructor)) static void haptics_default(void) { setenv("RT_HAPTICS", "off", 0); }

const RtGame rt_game = {
    .name = "DOOM Eternal",
    .exe = "DOOMEternalx64vk.exe",
#ifdef DOOM_EDITION_GOG
    .win_dir = "C:\\GOG Games\\DOOM Eternal",
#else
    .win_dir = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\DOOMEternal",
#endif
    .data_name = "doom-eternal-recomp",
    .log_name = "DOOMEternal-recomp",
    .env_prefix = "DOOMETERNAL",
    .steam_folder = "DOOMEternal",
    .steam_app_id = 782330,
    // The translated code only fits the build it was made from, so any other DOOMEternalx64vk.exe is refused. The
    // Steam release also only starts with Steam running and signed in to an account that owns the game (bought, or
    // borrowed through Family Sharing). The GOG release has no such check: there is no Galaxy client to ask.
#ifdef DOOM_EDITION_GOG
    .exe_sha256 = "998c2d64f51259a1b30cfcd1e24f8c809808b562428d25a0f03b1dd1a16ff43c",
#else
    .exe_sha256 = "69dc13e88d1c19133ead7950dc64ebcbd4a5a3f6bd6f9c336ebffe56df6a1c11",
    .steam_require_ownership = 1,
#endif
    .relaunch_prefix = "DOOMEternal",
    // The engine sizes its job pool to 2 workers here (it counts only the performance cores). With 6 the first hall of
    // e1m1 runs at 18 ms a frame instead of 21 ms on a 10-core M5. Appended after the user's arguments, so this wins.
    // (r_hdrDisplay is the user's again: the swap chain does HDR10 on EDR displays, src/render/rn_frame.m.)
    // net_enableTextToSpeech 0: voice chat's text-to-speech needs PlayFab Party's chat control, which needs the
    // Windows audio devices (Windows.Media.Devices + WASAPI) we don't provide. Left on, every visit to Settings asks
    // Party for its speech voices and waits out shellData_speechProfileRefreshTimeoutMS behind a "Loading..." notice (the short timeout is the backstop if the refresh still runs).
    .extra_args = (const char *const[]){ "+jobs_numThreads", "6", "+net_enableTextToSpeech", "0", "+shellData_speechProfileRefreshTimeoutMS", "250", NULL },
    // Saves are Steam Cloud files the game writes through ISteamRemoteStorage (FileWriteAsync / FileReadAsync), the
    // same ones the Windows release keeps: forwarded to the Steam client, so the Mac continues the Windows saves
    // (the GOG release keeps them in Galaxy's storage instead: src/galaxy.c)
    .cloud_save_dir = NULL,
    .cloud_prefix = NULL,
    .steam_remote_storage = 1,
    // the game hides the cursor and re-centers it every frame (SetCursorPos / GetCursorPos): a virtual cursor
    .virtual_cursor = 1,
    // id Tech 7 reads the mouse through Raw Input, its sensitivity scaled for the mouse's own counts (IOHID)
    .raw_mouse_hid = 0,   // IOHID counts: off (flooded the message queue; see framework hidmouse.m)
    .computer_name = "MAC",
    .pick_folder_msg = "Choose your DOOM Eternal game folder: the one that contains DOOMEternalx64vk.exe.",
    // Offline (no Steam client): no online sign-in retries and no web requests, as in DOOM-Recomp
    .steam_offline_logged_off = 1,
    .offline_no_http = 1,
};

// ---- the save sandbox (DOOMETERNAL_SAVE_SANDBOX=1, for test runs) ----
// DOOM Eternal keeps its saves in Steam Cloud through ISteamRemoteStorage, shared with the Windows release, so a test
// run could overwrite the player's campaign. In the sandbox, writes are kept away from the player's saves: campaign
// saves (GAME-AUTOSAVE<n>/...) all go to GAME-AUTOSAVE1/ (slot 2, the one given to testing), the profile to
// RECOMP-TEST/; any other write, delete, share, stream or setting is refused. Reads go through unchanged, except
// that PROFILE/x reads RECOMP-TEST/x once that exists (else every setting changed in a test run is lost at the next
// launch). DOOMETERNAL_SAVE_SANDBOX_CLEAR=1 also empties slot 2 through Steam, cloud copy included.
static int save_sandbox(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = rt_game_env("SAVE_SANDBOX");
        v = e && *e && strcmp(e, "0") != 0;
        if (v) rt_log("[steam] SAVE SANDBOX: campaign saves go to slot 2 (GAME-AUTOSAVE1), the profile to RECOMP-TEST/\n");
        const char *cl = rt_game_env("SAVE_SANDBOX_CLEAR");
        if (v && cl && *cl && strcmp(cl, "0") != 0 && rt_steam_storage_count() >= 0) {
            static char names[64][256]; int k = 0, n = rt_steam_storage_count();
            for (int i = 0; i < n && k < 64; i++) {
                int32_t sz; const char *nm = rt_steam_storage_file(i, &sz);
                if (nm && !strncmp(nm, "GAME-AUTOSAVE1/", 15)) snprintf(names[k++], sizeof names[0], "%s", nm);
            }
            for (int i = 0; i < k; i++) rt_log("[steam] sandbox clear: delete %s -> %d\n", names[i], rt_steam_storage_delete(names[i]));
            rt_log("[steam] sandbox clear: slot 2 emptied (%d files)\n", k);
        }
    }
    return v;
}
const char *rt_steam_storage_name(int op, const char *name, char *buf, size_t n) {
    static const char *const what[] = { "read", "write", "delete", "share", "stream", "setting", "list" };
    if (!save_sandbox()) return name;
    switch (op) {
    case RT_RS_LIST: return name;
    case RT_RS_READ:
        if (strncmp(name, "PROFILE/", 8)) return name;
        snprintf(buf, n, "RECOMP-TEST/%s", name + 8);
        return rt_steam_storage_exists(buf) ? buf : name;
    case RT_RS_WRITE:
        if (!strncmp(name, "GAME-AUTOSAVE", 13) && name[13] >= '0' && name[13] <= '9' && name[14] == '/')
            snprintf(buf, n, "GAME-AUTOSAVE1/%s", name + 15);
        else if (!strncmp(name, "PROFILE/", 8)) snprintf(buf, n, "RECOMP-TEST/%s", name + 8);
        else break;
        rt_log("[steam] sandbox: write %s -> %s\n", name, buf);
        return buf;
    case RT_RS_DELETE:   // only the sandbox's own slot
        if (strncmp(name, "GAME-AUTOSAVE1/", 15)) break;
        rt_log("[steam] sandbox: delete %s\n", name);
        return name;
    }
    rt_log("[steam] sandbox: refused %s %s\n", what[op], name);
    return NULL;
}
