/* Stands in for odin_sphere_leifthrasir.exe in the script tests: a Windows-subsystem program that writes its run log
 * the way the loader does. OSL_PROBE_* variables set its behaviour. Opens no window. */
#include "runtime_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static int setting(const char *name, int fallback) {
    const char *value = getenv(name);
    return value && *value ? atoi(value) : fallback;
}

int main(int argc, char **argv) {
    const char *logs = "..\\..\\..\\logs", *file = NULL;
    int keep = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--logs") && i + 1 < argc) logs = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) file = argv[++i];
        else if (!strcmp(argv[i], "--keep-log")) keep = 1;
    }
    const int code = setting("OSL_PROBE_EXIT", 0);
    if (setting("OSL_PROBE_NO_LOG", 0)) return code;
    char path[4200];
    if (!runtime_log_start(logs, file, path, sizeof(path))) return 3;
    atexit(runtime_log_flush);
    runtime_log_set_detailed(setting("OSL_PROBE_DETAILED", 1));
    runtime_log_install_cleanup();
    if (keep) runtime_log_keep();
    printf("[run] log %s\n", path);
    for (int i = 1; i < argc; ++i) printf("[probe] argument %s\n", argv[i]);
    runtime_log_flush();
    Sleep((DWORD)setting("OSL_PROBE_SLEEP_MS", 0));
    if (!code) runtime_log_mark_clean_exit();
    return code;
}
