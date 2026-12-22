/* Save data on host folders, driven by the game's own save and load call sequences.
 * Includes runtime_file.c so host writes and flushes can fail on demand. */
#define _GNU_SOURCE
#include "runtime.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#include <sddl.h>
#else
#include <ftw.h>
#endif

enum { WRITE_OK, WRITE_FAILS, WRITE_PARTIAL_THEN_FAILS, WRITE_SHORT };
static int write_mode, write_calls, fail_flush;
static ssize_t test_write(int fd, const void *data, size_t size) {
    ++write_calls;
    if (write_mode == WRITE_FAILS || (write_mode == WRITE_PARTIAL_THEN_FAILS && write_calls > 1)) { errno = ENOSPC; return -1; }
    if (write_mode == WRITE_PARTIAL_THEN_FAILS || write_mode == WRITE_SHORT) size = size > 300000 ? 300000 : size;
    return write(fd, data, (unsigned)size);
}
static int test_flush(int fd) {
    if (fail_flush) { errno = EIO; return -1; }
    return fsync(fd);
}
#define write(fd, data, size) test_write(fd, data, size)
#undef fsync
#define fsync(fd) test_flush(fd)
#include "../src/runtime_file.c"
#undef write
#undef fsync

static int checks, failures;
static const char *current = "";
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL line %d (%s): %s\n", __LINE__, current, #x); } } while (0)

static int32_t error_slot;
int32_t *runtime_errno(void) { return &error_slot; }
int32_t runtime_guest_errno(int host_errno) { return host_errno; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    return 0;
}

#define DAT_SIZE 1156096
#define ERR_EACCES ((int32_t)0x8002000d)
#define ERR_EROFS ((int32_t)0x8002001e)
typedef struct { int32_t user, pad; const char *title, *dir; const void *fingerprint; uint64_t blocks; uint32_t mode; uint8_t reserved[36]; } GuestMount;
typedef struct { char point[16]; uint8_t rest[48]; } GuestMountResult;
typedef struct { const void *buffer; uint64_t buffer_size, data_size; uint8_t reserved[32]; } GuestIcon;
_Static_assert(sizeof(GuestMount) == 80 && sizeof(GuestMountResult) == 64, "OrbisSaveDataMount layouts");

static ABI int32_t (*api_mount)(const GuestMount *, GuestMountResult *);
static ABI int32_t (*api_umount)(const void *);
static ABI int32_t (*api_set_param)(const void *, uint32_t, const void *, uint64_t);
static ABI int32_t (*api_icon)(const void *, const GuestIcon *);
static ABI int64_t (*api_open)(const char *, int, int);
static ABI int64_t (*api_close)(int);
static ABI int64_t (*api_read)(int, void *, uint64_t);
static ABI int64_t (*api_write)(int, const void *, uint64_t);
static ABI int64_t (*api_stat)(const char *, void *);
static ABI int64_t (*api_unlink)(const char *);
static ABI int64_t (*api_rename)(const char *, const char *);
static ABI int64_t (*api_truncate)(const char *, int64_t);

static char root[512];
static unsigned char payload[DAT_SIZE], buffer[DAT_SIZE];

static uint32_t crc32_of(const unsigned char *data, size_t size) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
/* The game's file: CRC32 of everything after it, then the data. */
static const unsigned char *make_save(unsigned progress) {
    for (size_t i = 4; i < DAT_SIZE; ++i) payload[i] = (unsigned char)(i * 31 + i / 257 + progress * 17);
    const uint32_t crc = crc32_of(payload + 4, DAT_SIZE - 4);
    memcpy(payload, &crc, 4);
    return payload;
}
static void host_path(char *out, size_t size, const char *title, const char *dir, const char *file) {
    snprintf(out, size, "%s/user/savedata/1/%s/%s%s", root, title, dir, file);
}
#define DAT "/OS2SAVEFILE00.DAT"
#define PARAM ".sce_sys/param.bin"
#define ICON ".sce_sys/icon0.png"
static long read_host(const char *path, unsigned char *out, size_t size) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    const size_t n = fread(out, 1, size, f);
    const int more = fgetc(f) != EOF;
    fclose(f);
    return more ? -2 : (long)n;
}
static void write_host(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) { CHECK(fwrite(data, 1, size, f) == size); fclose(f); }
}
static int holds(const char *title, const char *dir, unsigned progress) {
    char path[900];
    host_path(path, sizeof(path), title, dir, DAT);
    if (read_host(path, buffer, sizeof(buffer)) != DAT_SIZE) return 0;
    uint32_t stored;
    memcpy(&stored, buffer, 4);
    return stored == crc32_of(buffer + 4, DAT_SIZE - 4) && !memcmp(buffer, make_save(progress), DAT_SIZE);
}
static int metadata_is(const char *title, const char *dir, unsigned progress) {
    char path[900], expected[32], bytes[2048] = {0};
    snprintf(expected, sizeof(expected), "progress %u", progress);
    host_path(path, sizeof(path), title, dir, PARAM);
    if (read_host(path, (unsigned char *)bytes, sizeof(bytes)) != RUNTIME_SAVE_PARAM_SIZE || strcmp(bytes, expected)) return 0;
    memset(bytes, 0, sizeof(bytes));
    host_path(path, sizeof(path), title, dir, ICON);
    return read_host(path, (unsigned char *)bytes, sizeof(bytes)) == (long)strlen(expected) && !strcmp(bytes, expected);
}
static int entries(const char *title, const char *dir) {
    char path[900];
    int count = 0;
    host_path(path, sizeof(path), title, dir, "");
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d));) count += e->d_name[0] != '.';
    if (d) closedir(d);
    return count;
}

static int32_t guest_mount(const char *dir, uint32_t mode, GuestMountResult *result) {
    char name[32] = {0};
    snprintf(name, sizeof(name), "%s", dir);
    const GuestMount m = {.user = 1, .dir = name, .blocks = 0x140, .mode = mode};
    return api_mount(&m, result);
}
/* The game's save routine: a failed open, or a failed write after its close, returns without unmounting. */
static int32_t guest_save(const char *dir, unsigned progress, int exists) {
    GuestMountResult mounted;
    char path[128], param[RUNTIME_SAVE_PARAM_SIZE] = {0}, icon[32];
    int32_t error = guest_mount(dir, exists ? 2 : 0x16, &mounted), r;
    if (error < 0) return error;
    snprintf(path, sizeof(path), "%.16s" DAT, mounted.point);
    const int32_t fd = (int32_t)api_open(path, 0x602, 0777);
    if (fd < 0) return fd;
    write_calls = 0;
    const int32_t written = (int32_t)api_write(fd, make_save(progress), DAT_SIZE);
    if (written < 0) { api_close(fd); return written; }
    api_close(fd);
    snprintf(param, 128, "progress %u", progress);
    snprintf(icon, sizeof(icon), "progress %u", progress);
    if ((r = api_set_param(&mounted, 0, param, sizeof(param)))) error = r;
    const GuestIcon picture = {.buffer = icon, .buffer_size = strlen(icon), .data_size = strlen(icon)};
    if ((r = api_icon(&mounted, &picture))) error = r;
    if ((r = api_umount(&mounted)) < 0) error = r;
    return error;
}
static int32_t guest_load(const char *dir, unsigned progress) {
    GuestMountResult mounted;
    char path[128];
    unsigned char stat_buffer[120];
    int32_t error = guest_mount(dir, 1, &mounted);
    if (error < 0) return error;
    snprintf(path, sizeof(path), "%.16s" DAT, mounted.point);
    error = (int32_t)api_stat(path, stat_buffer);
    const int32_t fd = error < 0 ? error : (int32_t)api_open(path, 0, 0);
    if (fd >= 0) {
        CHECK(api_read(fd, buffer, DAT_SIZE) == DAT_SIZE);
        CHECK(!memcmp(buffer, make_save(progress), DAT_SIZE));
        api_close(fd);
    }
    CHECK(api_umount(&mounted) == 0);
    return fd < 0 ? fd : 0;
}

#ifndef _WIN32
static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    return remove(path);
}
#endif
static void reset_saves(void) {
    char path[900];
    for (int i = 0; i < 16; ++i) {
        char point[16] = {0};
        snprintf(point, sizeof(point), "/savedata%d", i);
        api_umount(point);
    }
    snprintf(path, sizeof(path), "%s/user/savedata", root);
#ifdef _WIN32
    compat_remove_tree(path);
#else
    nftw(path, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
#endif
    runtime_savedata_configure("CUSA03873");
}
/* A save the port made, then its DAT replaced by the player's own copy; the port's sce_sys folder stays. */
static void import_save(const char *title, const char *dir, unsigned progress) {
    char path[900];
    CHECK(guest_save(dir, 1, 0) == 0);
    host_path(path, sizeof(path), title, dir, DAT);
    remove(path);
    write_host(path, make_save(progress), DAT_SIZE);
}

static void test_native(void) {
    current = "native save";
    reset_saves();
    CHECK(guest_load("SAVEDATA00", 0) < 0);
    CHECK(guest_save("SAVEDATA00", 1, 0) == 0);
    CHECK(holds("CUSA03873", "SAVEDATA00", 1) && metadata_is("CUSA03873", "SAVEDATA00", 1));
    for (unsigned progress = 2; progress < 5; ++progress) {
        CHECK(guest_save("SAVEDATA00", progress, 1) == 0);
        CHECK(holds("CUSA03873", "SAVEDATA00", progress) && metadata_is("CUSA03873", "SAVEDATA00", progress));
        CHECK(guest_load("SAVEDATA00", progress) == 0);
    }
    CHECK(entries("CUSA03873", "SAVEDATA00") == 1);
}

static void test_imported(void) {
#ifdef _WIN32
    static const struct { const char *name; DWORD attributes; const char *access; } kinds[] = {
        {"imported, plain", FILE_ATTRIBUTE_NORMAL, NULL}, {"imported, read-only", FILE_ATTRIBUTE_READONLY, NULL},
        {"imported, hidden", FILE_ATTRIBUTE_HIDDEN, NULL}, {"imported, system", FILE_ATTRIBUTE_SYSTEM, NULL},
        {"imported, read-only hidden system", FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM, NULL},
        {"imported, access list grants reading only", FILE_ATTRIBUTE_NORMAL, "D:P(A;;FR;;;WD)"}};
#else
    static const struct { const char *name; mode_t mode; } kinds[] = {{"imported, plain", 0644}, {"imported, read-only", 0444}};
#endif
    for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); ++i) {
        char path[900];
        current = kinds[i].name;
        reset_saves();
        import_save("CUSA03873", "SAVEDATA00", 40);
        host_path(path, sizeof(path), "CUSA03873", "SAVEDATA00", DAT);
#ifdef _WIN32
        CHECK(SetFileAttributesA(path, kinds[i].attributes));
        if (kinds[i].access) {
            PSECURITY_DESCRIPTOR access = NULL;
            CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorA(kinds[i].access, SDDL_REVISION_1, &access, NULL));
            CHECK(SetFileSecurityA(path, DACL_SECURITY_INFORMATION, access));
            LocalFree(access);
        }
#else
        CHECK(chmod(path, kinds[i].mode) == 0);
#endif
        const int failed_before = failures;
        CHECK(guest_load("SAVEDATA00", 40) == 0);
        const int32_t first = guest_save("SAVEDATA00", 41, 1);
        CHECK(first == 0);
        CHECK(holds("CUSA03873", "SAVEDATA00", 41) && metadata_is("CUSA03873", "SAVEDATA00", 41));
        CHECK(guest_save("SAVEDATA00", 42, 1) == 0);
        CHECK(guest_load("SAVEDATA00", 42) == 0);
        CHECK(holds("CUSA03873", "SAVEDATA00", 42) && metadata_is("CUSA03873", "SAVEDATA00", 42));
        CHECK(entries("CUSA03873", "SAVEDATA00") == 1);
        printf("  %-44s %s (first save 0x%08x)\n", kinds[i].name, failures == failed_before ? "saved" : "NOT SAVED", (unsigned)first);
    }
    current = "imported without sce_sys";
    char path[900];
    host_path(path, sizeof(path), "CUSA03873", "SAVEDATA00", PARAM);
    remove(path);
    host_path(path, sizeof(path), "CUSA03873", "SAVEDATA00", ICON);
    remove(path);
    host_path(path, sizeof(path), "CUSA03873", "SAVEDATA00", ".sce_sys");
    CHECK(rmdir(path) == 0);
    CHECK(guest_save("SAVEDATA00", 43, 1) == 0);
    CHECK(holds("CUSA03873", "SAVEDATA00", 43) && metadata_is("CUSA03873", "SAVEDATA00", 43));
}

static void test_read_only_mount(void) {
    current = "read-only mount";
    reset_saves();
    CHECK(guest_save("SAVEDATA00", 1, 0) == 0);
    GuestMountResult mounted;
    char path[128], other[128];
    CHECK(guest_mount("SAVEDATA00", 1, &mounted) == 0);
    snprintf(path, sizeof(path), "%.16s" DAT, mounted.point);
    snprintf(other, sizeof(other), "%.16s/OTHER.DAT", mounted.point);
    CHECK((int32_t)api_open(path, 0x602, 0777) == ERR_EROFS);
    CHECK((int32_t)api_open(path, 2, 0) == ERR_EROFS);
    CHECK((int32_t)api_unlink(path) == ERR_EROFS);
    CHECK((int32_t)api_rename(path, other) == ERR_EROFS);
    CHECK((int32_t)api_truncate(path, 0) == ERR_EROFS);
    CHECK(api_umount(&mounted) == 0);
    CHECK(holds("CUSA03873", "SAVEDATA00", 1));
    CHECK(guest_save("SAVEDATA00", 2, 1) == 0);
    CHECK(guest_load("SAVEDATA00", 2) == 0);
}

/* After a failed save: the error reached the game, the previous save is whole, and the same session can save again. */
static void expect_kept(int32_t result) {
    write_mode = WRITE_OK;
    fail_flush = 0;
    CHECK(result < 0);
    CHECK(holds("CUSA03873", "SAVEDATA00", 7) && metadata_is("CUSA03873", "SAVEDATA00", 7));
}
static void test_failures(void) {
    char path[900];
    reset_saves();
    CHECK(guest_save("SAVEDATA00", 7, 0) == 0);
    static const struct { const char *name; int mode, flush; } kinds[] = {
        {"write fails", WRITE_FAILS, 0}, {"partial write", WRITE_PARTIAL_THEN_FAILS, 0}, {"flush fails", WRITE_OK, 1}};
    for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); ++i) {
        current = kinds[i].name;
        write_mode = kinds[i].mode;
        fail_flush = kinds[i].flush;
        expect_kept(guest_save("SAVEDATA00", 8, 1));
        CHECK(entries("CUSA03873", "SAVEDATA00") == 1);
        CHECK(guest_load("SAVEDATA00", 7) == 0);
        CHECK(guest_save("SAVEDATA00", 7, 1) == 0);
    }

    current = "short writes are completed";
    write_mode = WRITE_SHORT;
    CHECK(guest_save("SAVEDATA00", 9, 1) == 0);
    write_mode = WRITE_OK;
    CHECK(holds("CUSA03873", "SAVEDATA00", 9));
    CHECK(guest_save("SAVEDATA00", 7, 1) == 0);

    current = "open fails";
    host_path(path, sizeof(path), "CUSA03873", "SAVEDATA00", DAT ".osl-tmp");
    CHECK(mkdir(path, 0755) == 0);
    expect_kept(guest_save("SAVEDATA00", 8, 1));
    CHECK(rmdir(path) == 0);
    CHECK(guest_save("SAVEDATA00", 7, 1) == 0);

#ifdef _WIN32
    current = "file locked by another program";
    host_path(path, sizeof(path), "CUSA03873", "SAVEDATA00", DAT);
    CHECK(SetFileAttributesA(path, FILE_ATTRIBUTE_READONLY));
    HANDLE locked = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(locked != INVALID_HANDLE_VALUE);
    expect_kept(guest_save("SAVEDATA00", 8, 1));
    CHECK(GetFileAttributesA(path) & FILE_ATTRIBUTE_READONLY);
    CloseHandle(locked);
    CHECK(guest_save("SAVEDATA00", 10, 1) == 0);
    CHECK(holds("CUSA03873", "SAVEDATA00", 10) && metadata_is("CUSA03873", "SAVEDATA00", 10));
#endif
}

static void test_interrupted(void) {
    current = "game stopped while saving";
    reset_saves();
    CHECK(guest_save("SAVEDATA00", 1, 0) == 0);
    GuestMountResult mounted;
    char path[128];
    CHECK(guest_mount("SAVEDATA00", 2, &mounted) == 0);
    snprintf(path, sizeof(path), "%.16s" DAT, mounted.point);
    const int32_t fd = (int32_t)api_open(path, 0x602, 0777);
    CHECK(fd >= 0);
    CHECK(api_write(fd, make_save(2), 5000) == 5000);
    CHECK(holds("CUSA03873", "SAVEDATA00", 1));
    api_close(fd);
    CHECK(api_umount(&mounted) == 0);

    char leftover[900];
    host_path(leftover, sizeof(leftover), "CUSA03873", "SAVEDATA00", DAT ".osl-tmp");
    write_host(leftover, "partial", 7);
    CHECK(guest_save("SAVEDATA00", 3, 1) == 0);
    CHECK(holds("CUSA03873", "SAVEDATA00", 3));
    CHECK(entries("CUSA03873", "SAVEDATA00") == 1);
}

/* CUSA05083 1.00 / 1.01, CUSA01290 1.00 / 1.02, CUSA05262 1.00 / 1.01 and CUSA03873 HK / Asia save by title. */
static void test_isolation(void) {
    static const char *titles[] = {"CUSA05083", "CUSA01290", "CUSA05262", "CUSA03873"};
    const unsigned count = sizeof(titles) / sizeof(*titles);
    current = "titles and slots";
    reset_saves();
    for (unsigned i = 0; i < count; ++i) {
        runtime_savedata_configure(titles[i]);
        import_save(titles[i], "SAVEDATA00", 20 + i);
        import_save(titles[i], "SAVEDATA01", 30 + i);
    }
    for (unsigned i = 0; i < count; ++i) {
        runtime_savedata_configure(titles[i]);
        CHECK(guest_save("SAVEDATA00", 50 + i, 1) == 0);
        for (unsigned k = 0; k < count; ++k) {
            CHECK(holds(titles[k], "SAVEDATA00", k <= i ? 50 + k : 20 + k));
            CHECK(holds(titles[k], "SAVEDATA01", 30 + k) && metadata_is(titles[k], "SAVEDATA01", 1));
        }
        CHECK(guest_load("SAVEDATA00", 50 + i) == 0);
        CHECK(guest_load("SAVEDATA01", 30 + i) == 0);
    }
}

#define RESOLVE(function, name, from) CHECK((*(uintptr_t *)&(function) = from(name)) != 0)
int main(void) {
    char app0[600], user[600];
    snprintf(root, sizeof(root), "%s", OSL_SAVEDATA_TEST_ROOT);
    mkdir(root, 0755);
    snprintf(app0, sizeof(app0), "%s/app0", root);
    snprintf(user, sizeof(user), "%s/user", root);
    mkdir(app0, 0755);
    runtime_file_configure(app0, user);
    ABI int32_t (*initialize)(const void *);
    RESOLVE(initialize, "sceSaveDataInitialize", runtime_savedata_resolve);
    RESOLVE(api_mount, "sceSaveDataMount", runtime_savedata_resolve);
    RESOLVE(api_umount, "sceSaveDataUmount", runtime_savedata_resolve);
    RESOLVE(api_set_param, "sceSaveDataSetParam", runtime_savedata_resolve);
    RESOLVE(api_icon, "sceSaveDataSaveIcon", runtime_savedata_resolve);
    RESOLVE(api_open, "sceKernelOpen", runtime_file_resolve);
    RESOLVE(api_close, "sceKernelClose", runtime_file_resolve);
    RESOLVE(api_read, "sceKernelRead", runtime_file_resolve);
    RESOLVE(api_write, "sceKernelWrite", runtime_file_resolve);
    RESOLVE(api_stat, "sceKernelStat", runtime_file_resolve);
    RESOLVE(api_unlink, "sceKernelUnlink", runtime_file_resolve);
    RESOLVE(api_rename, "sceKernelRename", runtime_file_resolve);
    RESOLVE(api_truncate, "sceKernelTruncate", runtime_file_resolve);
    if (!failures) {
        CHECK(initialize(NULL) == 0);
        test_native();
        test_imported();
        test_read_only_mount();
        test_failures();
        test_interrupted();
        test_isolation();
        reset_saves();
    }
    printf("save data: %s (%d checks, %d failed)\n", failures ? "FAIL" : "OK", checks, failures);
    return failures ? 1 : 0;
}
