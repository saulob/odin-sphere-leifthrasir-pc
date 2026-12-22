#define _GNU_SOURCE
#include "runtime.h"
#include "shop_watch.h"

#include <pthread.h>
#include <stdio.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/uio.h>
#include <unistd.h>
#endif

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static OslShopWatch watch;
static uint64_t root;

static int read_guest(uint64_t address, void *out, size_t size) {
#ifdef _WIN32
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (const void *)(uintptr_t)address, out, size, &got) && got == size;
#else
    struct iovec local = {out, size}, remote = {(void *)(uintptr_t)address, size};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == (ssize_t)size;
#endif
}

void runtime_shop_start(const unsigned char *image, uint64_t size) {
    char error[160] = "";
    const uint64_t offset = osl_shop_find(image, size, error, sizeof(error));
    if (offset) root = (uint64_t)(uintptr_t)image + offset;
    else printf("Shop: sales are not logged: %s\n", error);
}

void runtime_shop_pad_read(uint32_t buttons) {
    if (!root || pthread_mutex_trylock(&lock)) return;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    char line[512];
    if (osl_shop_watch_step(&watch, read_guest, root, buttons, (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000, line,
                            sizeof(line)))
        puts(line);
    pthread_mutex_unlock(&lock);
}
