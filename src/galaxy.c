// Galaxy64.dll for the GOG release. The GOG build of DOOMEternalx64vk.exe talks to GOG Galaxy where the Steam build
// talks to Steam: it imports the Galaxy SDK's twelve entry points (galaxy::api::Init, ProcessData, Shutdown, GetError
// and one accessor per interface) and calls the interfaces through their vtables. There is no Galaxy client for the
// runtime to bridge to, so this is Galaxy as a PC without the client has it:
//   - Init succeeds, and IStorage (where the game keeps its saved games and profile) works on a local folder,
//     ~/Library/Application Support/<data_name>/galaxy-storage;
//   - every other accessor (User, Friends, Stats, Matchmaking, Apps, Utils, ListenerRegistrar) returns NULL. The game
//     checks each one ("Friends() == NULL", "Apps is NULL, defaulting to english"...) and goes on without it: no
//     sign-in, achievements, friends or lobbies.
// The Steam build never calls any of this (the functions are only reached through the GOG exe's import table).
//
// IStorage's vtable as the game's SDK has it (MSVC: the virtual destructor is slot 0), each slot named by the error
// string the game logs after calling it: FileWrite +0x08, FileRead +0x10, FileDelete +0x18, FileExists +0x20,
// GetFileSize +0x28, GetFileTimestamp +0x30, GetFileCount +0x38, GetFileNameByIndex +0x40,
// GetFileNameCopyByIndex +0x48; the slots after those share files with other users. IError: GetName +0x08,
// GetMsg +0x10, GetType +0x18.
#include "rt.h"
#include "game.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ---- the last error of the calling thread (galaxy::api::GetError): cleared by every call, set by a failing one ----
static _Thread_local char err_msg[512];
static _Thread_local int err_set;
static uint64_t err_obj;   // the guest-visible IError
static void ok(void) { err_set = 0; }
static void fail(const char *fmt, const char *name) {
    snprintf(err_msg, sizeof err_msg, fmt, name ? name : "");
    err_set = 1;
}
static void err_dtor(CPU *c) { RET(A0); }
static void err_name(CPU *c) { RET(G("RuntimeError")); }
static void err_text(CPU *c) { RET(G(err_msg)); }
static void err_type(CPU *c) { RET(3); }   // IError::RUNTIME_ERROR

// ---- IStorage on a folder ----
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char root[PATH_MAX];
static char **names; static int nnames;   // the listing GetFileCount made, for the two GetFileName*ByIndex

static void mkdirs(char *path) {   // every folder of a file's path
    for (char *s = path + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(path, 0755); *s = '/'; }
}
static void storage_root(void) {
    if (root[0]) return;
    const char *d = rt_game_env("DATA_DIR");
    if (d) snprintf(root, sizeof root, "%s/galaxy-storage", d);
    else snprintf(root, sizeof root, "%s/Library/Application Support/%s/galaxy-storage", getenv("HOME") ? getenv("HOME") : "/tmp", rt_game.data_name);
    char probe[PATH_MAX + 2]; snprintf(probe, sizeof probe, "%s/x", root); mkdirs(probe);
    rt_log("[galaxy] storage: %s\n", root);
}
// a Galaxy file name -> its host path (0: not a name we store)
static int host_path(uint64_t gname, char *out, size_t n) {
    const char *name = PTR(gname);
    if (!name || !*name || strlen(name) > 512) return 0;
    char rel[520]; size_t k = 0;
    for (const char *s = name; *s; s++) rel[k++] = *s == '\\' ? '/' : *s;
    rel[k] = 0;
    if (rel[0] == '/' || strstr(rel, "..")) return 0;
    storage_root();
    snprintf(out, n, "%s/%s", root, rel);
    return 1;
}
static void list_dir(const char *dir, const char *prefix) {
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;   // (also our own ".tmp" files and .DS_Store)
        char path[PATH_MAX], rel[PATH_MAX]; struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        snprintf(rel, sizeof rel, "%s%s", prefix, e->d_name);
        if (stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) { strlcat(rel, "/", sizeof rel); list_dir(path, rel); }
        else if (S_ISREG(st.st_mode)) { names = realloc(names, sizeof *names * (size_t)(nnames + 1)); names[nnames++] = strdup(rel); }
    }
    closedir(d);
}

static void st_dtor(CPU *c) { RET(A0); }
// void FileWrite(const char *fileName, const void *data, uint32_t dataSize): whole files, replaced atomically
static void st_write(CPU *c) {
    char path[PATH_MAX], tmp[PATH_MAX + 8]; const char *name = PTR(A1); uint32_t size = (uint32_t)A3;
    ok();
    if (!host_path(A1, path, sizeof path)) { fail("FileWrite: invalid file name \"%s\"", name); return; }
    pthread_mutex_lock(&lock);
    mkdirs(path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    int good = f && (!size || fwrite(PTR(A2), 1, size, f) == size);
    if (f && fclose(f)) good = 0;
    if (good && rename(tmp, path)) good = 0;
    if (!good) { unlink(tmp); fail("FileWrite: could not write \"%s\"", name); rt_log("[galaxy] FileWrite %s (%u bytes) failed: %s\n", name, size, strerror(errno)); }
    pthread_mutex_unlock(&lock);
}
// uint32_t FileRead(const char *fileName, void *data, uint32_t dataSize) -> bytes read
static void st_read(CPU *c) {
    char path[PATH_MAX]; const char *name = PTR(A1); uint32_t got = 0;
    ok();
    if (!host_path(A1, path, sizeof path)) { fail("FileRead: invalid file name \"%s\"", name); RET(0); return; }
    pthread_mutex_lock(&lock);
    FILE *f = fopen(path, "rb");
    if (f) { got = (uint32_t)fread(PTR(A2), 1, (uint32_t)A3, f); fclose(f); }
    else fail("FileRead: file \"%s\" not found", name);
    pthread_mutex_unlock(&lock);
    RET(got);
}
// void FileDelete(const char *fileName)
static void st_delete(CPU *c) {
    char path[PATH_MAX]; const char *name = PTR(A1);
    ok();
    if (!host_path(A1, path, sizeof path)) { fail("FileDelete: invalid file name \"%s\"", name); return; }
    pthread_mutex_lock(&lock);
    if (unlink(path) && errno != ENOENT) fail("FileDelete: could not delete \"%s\"", name);
    pthread_mutex_unlock(&lock);
}
// bool FileExists(const char *fileName)
static void st_exists(CPU *c) {
    char path[PATH_MAX]; struct stat st;
    ok();
    RET(host_path(A1, path, sizeof path) && !stat(path, &st) && S_ISREG(st.st_mode));
}
// uint32_t GetFileSize(const char *fileName); uint32_t GetFileTimestamp(const char *fileName) (Unix time)
static void st_stat(CPU *c, int timestamp) {
    char path[PATH_MAX]; struct stat st; const char *name = PTR(A1);
    ok();
    if (!host_path(A1, path, sizeof path) || stat(path, &st) || !S_ISREG(st.st_mode)) { fail("file \"%s\" not found", name); RET(0); return; }
    RET(timestamp ? (uint32_t)st.st_mtime : (uint32_t)st.st_size);
}
static void st_size(CPU *c) { st_stat(c, 0); }
static void st_time(CPU *c) { st_stat(c, 1); }
// uint32_t GetFileCount(): lists the folder; the indices of the calls below refer to this listing
static void st_count(CPU *c) {
    ok();
    pthread_mutex_lock(&lock);
    storage_root();
    for (int i = 0; i < nnames; i++) free(names[i]);
    nnames = 0;
    list_dir(root, "");
    RET((uint32_t)nnames);
    pthread_mutex_unlock(&lock);
}
// const char *GetFileNameByIndex(uint32_t index)
static void st_name(CPU *c) {
    static _Thread_local char buf[PATH_MAX];
    uint32_t i = (uint32_t)A1;
    ok(); buf[0] = 0;
    pthread_mutex_lock(&lock);
    if (i < (uint32_t)nnames) strlcpy(buf, names[i], sizeof buf); else fail("GetFileNameByIndex: index out of range%s", "");
    pthread_mutex_unlock(&lock);
    RET(G(buf));
}
// void GetFileNameCopyByIndex(uint32_t index, char *buffer, uint32_t bufferLength)
static void st_name_copy(CPU *c) {
    uint32_t i = (uint32_t)A1, n = (uint32_t)A3; char *out = PTR(A2);
    ok();
    if (!out || !n) { fail("GetFileNameCopyByIndex: no buffer%s", ""); return; }
    out[0] = 0;
    pthread_mutex_lock(&lock);
    if (i < (uint32_t)nnames) strlcpy(out, names[i], n); else fail("GetFileNameCopyByIndex: index out of range%s", "");
    pthread_mutex_unlock(&lock);
}
// the sharing slots (FileShare, DownloadSharedFile...): the game uses none of them
static void st_unused(CPU *c) {
    static int said; if (!said++) rt_log("[galaxy] IStorage: a file sharing method was called (not implemented)\n");
    fail("not available offline%s", ""); RET(0);
}

static uint64_t make_object(const gfn *slots, int n, int total, gfn rest, const char *what) {
    uint64_t *vt = calloc((size_t)total, 8);
    for (int i = 0; i < total; i++) vt[i] = rt_host_fn(i < n ? slots[i] : rest, what);
    uint64_t *obj = calloc(2, 8);
    obj[0] = G(vt);
    return G(obj);
}
static uint64_t storage_obj;
static int inited;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static void make_objects(void) {
    static const gfn st[] = { st_dtor, st_write, st_read, st_delete, st_exists, st_size, st_time, st_count, st_name, st_name_copy };
    static const gfn er[] = { err_dtor, err_name, err_text, err_type };
    storage_obj = make_object(st, 10, 24, st_unused, "galaxy::api::IStorage");
    err_obj = make_object(er, 4, 4, err_dtor, "galaxy::api::IError");
}

// ---- the imports ----
// void galaxy::api::Init(const InitOptions &)
void I_galaxy64_dll__Init_api_galaxy__YAXAEBUInitOptions_12__Z(CPU *c) {
    pthread_once(&once, make_objects);
    ok();
    if (rt_game_env("GALAXY_OFF")) {   // as a PC where Galaxy64.dll cannot start: the game runs without its platform layer
        fail("GOG Galaxy is switched off (%s_GALAXY_OFF)", rt_game.env_prefix);
        rt_log("[galaxy] Init: failing as asked\n");
        return;
    }
    inited = 1;
    rt_log("[galaxy] Init: offline (no GOG Galaxy client on macOS); storage is local, no sign-in\n");
}
void I_galaxy64_dll__Shutdown_api_galaxy__YAXXZ(CPU *c) { inited = 0; ok(); }
void I_galaxy64_dll__ProcessData_api_galaxy__YAXXZ(CPU *c) { ok(); }   // (delivers listener callbacks: there are none)
// const IError *galaxy::api::GetError()
void I_galaxy64_dll__GetError_api_galaxy__YAPEBVIError_12_XZ(CPU *c) {
    pthread_once(&once, make_objects);
    RET(err_set ? err_obj : 0);
}
void I_galaxy64_dll__Storage_api_galaxy__YAPEAVIStorage_12_XZ(CPU *c) { ok(); RET(inited ? storage_obj : 0); }
static void absent(CPU *c, const char *what, int *said) {
    if (!(*said)++) rt_log("[galaxy] %s() -> NULL (offline)\n", what);
    ok(); RET(0);
}
#define ABSENT(sym, what) void sym(CPU *c) { static int said; absent(c, what, &said); }
ABSENT(I_galaxy64_dll__User_api_galaxy__YAPEAVIUser_12_XZ, "User")
ABSENT(I_galaxy64_dll__Friends_api_galaxy__YAPEAVIFriends_12_XZ, "Friends")
ABSENT(I_galaxy64_dll__Stats_api_galaxy__YAPEAVIStats_12_XZ, "Stats")
ABSENT(I_galaxy64_dll__Matchmaking_api_galaxy__YAPEAVIMatchmaking_12_XZ, "Matchmaking")
ABSENT(I_galaxy64_dll__Apps_api_galaxy__YAPEAVIApps_12_XZ, "Apps")
ABSENT(I_galaxy64_dll__Utils_api_galaxy__YAPEAVIUtils_12_XZ, "Utils")
ABSENT(I_galaxy64_dll__ListenerRegistrar_api_galaxy__YAPEAVIListenerRegistrar_12_XZ, "ListenerRegistrar")
