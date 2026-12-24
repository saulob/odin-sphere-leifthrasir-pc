/* Native x86-64 loader: maps the prepared PS4 image and runs the original code on the host CPU. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <inttypes.h>
#include "runtime.h"
#include "trophies/trophy_runtime.h"
#include "oslgpu.h"
#include "osl_button_config.h"
#include "osl_cheats.h"
#include "runtime_cheats.h"
#include "osl_launcher.h"
#include "osl_resolution.h"
#include "osl_version.h"
#include "runtime_log.h"
#include "crash_report.h"
#include "hang_watchdog.h"
#include "isa_emulate.h"
#include "lzcnt_compat.h"
#include "text_glyphs.h"
#include <cpuid.h>
#if !defined(__x86_64__) || !defined(__GNUC__)
#error Odin Sphere Leifthrasir PC requires x86-64 GCC or Clang (including MinGW).
#endif
#ifdef _WIN32
#include <windows.h>
#include <signal.h>
#else
#include <sys/mman.h>
#include <malloc.h>
#include <unistd.h>
#include <signal.h>
#include <ucontext.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#endif

typedef struct { uint64_t address, size, flags; } Segment;
typedef struct { uint64_t target, kind, value, addend; } Reloc;
static char (*names)[128];
static uint64_t import_count;
static unsigned char *image;
static const OslResolution *render_resolution=&osl_resolutions[0];
static const OslAspectRatio *aspect_ratio=&osl_aspect_ratios[0];
static OslResolution render_target;
static size_t page_size;
typedef struct { uint64_t base, size, init, tls_address, tls_memsz, tls_filesz, tls_module; } LinkedModule;
static LinkedModule modules[16];
static uint64_t module_count;
static int entered_game;
static int gpu_enabled;
static uint64_t start_ms;
static const char *crash_game_build;
static char host_os[192] = "unknown";

static uint64_t monotonic_ms(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
#endif
}
/* The port version, operating system and processor of this run, for bug reports. */
static void log_host(void) {
    char os[192] = "unknown", cpu[49] = "unknown";
#ifdef _WIN32
    typedef LONG (WINAPI *VersionQuery)(OSVERSIONINFOW *);
    OSVERSIONINFOW version = {.dwOSVersionInfoSize = sizeof(version)};
    VersionQuery query = (VersionQuery)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    if (query && !query(&version))
        snprintf(os, sizeof(os), "Windows %lu.%lu.%lu", version.dwMajorVersion, version.dwMinorVersion, version.dwBuildNumber);
#else
    struct utsname host;
    char distribution[128] = "";
    FILE *release = fopen("/etc/os-release", "r");
    for (char line[256]; release && fgets(line, sizeof(line), release);)
        if (!strncmp(line, "PRETTY_NAME=", 12)) {
            const char *value = line + 12 + (line[12] == '"');
            snprintf(distribution, sizeof(distribution), "%.*s", (int)strcspn(value, "\"\n"), value);
            break;
        }
    if (release) fclose(release);
    if (!uname(&host))
        snprintf(os, sizeof(os), "%s %s%s%s", host.sysname, host.release, distribution[0] ? ", " : "", distribution);
#endif
    unsigned brand[12] = {0};
    if (__get_cpuid_max(0x80000000u, NULL) >= 0x80000004u) {
        for (unsigned leaf = 0; leaf < 3; ++leaf)
            __get_cpuid(0x80000002u + leaf, &brand[leaf * 4], &brand[leaf * 4 + 1], &brand[leaf * 4 + 2], &brand[leaf * 4 + 3]);
        const char *name = (const char *)brand;
        while (*name == ' ') ++name;
        if (*name) snprintf(cpu, sizeof(cpu), "%.48s", name);
    }
    snprintf(host_os, sizeof(host_os), "%s", os);
    printf("[run] Odin Sphere Leifthrasir PC %s, %s\n[run] CPU %s\n", OSL_VERSION_STRING, os, cpu);
}

#ifdef _WIN32
static int log_started;
#endif
static void fail(const char *message) {
    fprintf(stderr, "ERROR: %s\n", message);
#ifdef _WIN32
    /* No console: without the run log the message would be lost. */
    if (!log_started) MessageBoxA(NULL, message, "Odin Sphere Leifthrasir", MB_OK | MB_ICONERROR);
#endif
    exit(1);
}
/* For failures after the GPU threads started: exit() would run destructors under them. */
static void fail_running(const char *message) { fprintf(stderr, "ERROR: %s\n", message); runtime_log_flush(); _exit(1); }
static uint64_t read64(FILE *f) {
    unsigned char b[8];
    if (fread(b, 1, 8, f) != 8) fail("truncated boot file");
    uint64_t n = 0;
    for (int i = 7; i >= 0; --i) n = (n << 8) | b[i];
    return n;
}
static size_t round_page(size_t size) { return (size + page_size - 1) & ~(page_size - 1); }
static void *allocate(size_t size) {
    void *low=runtime_low_map(size,PROT_READ|PROT_WRITE);
    if (low) return low;
#ifdef _WIN32
    void *p = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) fail("VirtualAlloc failed");
#else
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) fail("mmap failed");
#endif
    return p;
}
static void protect(void *p, size_t size, unsigned flags) {
#ifdef _WIN32
    DWORD old, mode = PAGE_NOACCESS;
    if (flags & 1) mode = (flags & 2) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    else if (flags & 2) mode = PAGE_READWRITE;
    else if (flags & 4) mode = PAGE_READONLY;
    if (!VirtualProtect(p, size, mode, &old)) fail("VirtualProtect failed");
    FlushInstructionCache(GetCurrentProcess(), p, size);
#else
    int mode = ((flags & 4) ? PROT_READ : 0) | ((flags & 2) ? PROT_WRITE : 0) | ((flags & 1) ? PROT_EXEC : 0);
    if (mprotect(p, size, mode)) fail("mprotect failed");
#endif
}
static ABI __attribute__((noreturn)) void unresolved(uint32_t id, uintptr_t argument) {
    if (id >= import_count) fail("bad import trap index");
    printf("STOP: first unsupported PS4 import: %s (index %u)\n", names[id], id);
    printf("API: %s\n", runtime_import_name(names[id]));
    printf("Caller return offset: 0x%" PRIxPTR "; first argument: 0x%" PRIxPTR "\n",
           (uintptr_t)__builtin_return_address(0) - (uintptr_t)image, argument);
    uintptr_t caller=(uintptr_t)__builtin_return_address(0)-(uintptr_t)image;
    for (uint64_t m=0;m<module_count;++m)
        if (caller>=modules[m].base && caller-modules[m].base<modules[m].size)
            printf("Caller in linked module %" PRIu64 " (%s): +0x%" PRIxPTR "\n",m,m==0 ? "libc.prx" : "system module",caller-modules[m].base);
    runtime_report();
    puts(entered_game ? "Original guest entry instructions executed; game initialization is incomplete." :
                        "Native libc initialization is incomplete; game entry has not run.");
    runtime_log_flush();
    _exit(20); /* no destructors: GPU, audio and guest threads are still running */
}
#ifndef _WIN32
/* enter_on_stack(entry, arg0, arg1, stack_top): call entry(arg0,arg1) on a new stack. */
void enter_on_stack(void *entry, void *arg0, void *arg1, void *top);
__asm__(".text\n.globl enter_on_stack\nenter_on_stack:\n"
        " push %rbp\n mov %rsp,%rbp\n and $-16,%rcx\n mov %rcx,%rsp\n"
        " mov %rdi,%rax\n mov %rsi,%rdi\n mov %rdx,%rsi\n call *%rax\n"
        " mov %rbp,%rsp\n pop %rbp\n ret\n");
#endif
static ABI void guest_exit(void) { puts("Runtime: process finalizer callback reached"); }
static void log_cpu(void) {
    char sets[96];
    const IsaHostFeatures host=isa_host_features();
    if (isa_present_sets(host,sets,sizeof(sets))) printf("CPU: native %s\n",sets);
    if (isa_missing_sets(host,1,sets,sizeof(sets))) printf("CPU: handled in software: %s\n",sets);
    if (isa_missing_sets(host,0,sets,sizeof(sets))) printf("CPU: missing %s, which cannot be emulated\n",sets);
}
/* An OslGraphicsCheck for the processor, which runs the game's PS4 (Jaguar) code directly. */
static int cpu_usable(char *cause, size_t cause_size, char *advice, size_t advice_size) {
    char missing[96];
    if (!isa_missing_sets(isa_host_features(),0,missing,sizeof(missing))) return 1;
    snprintf(cause,cause_size,"This processor lacks %s, which the game's PS4 code needs.",missing);
    snprintf(advice,advice_size,"The game needs an Intel Core 2nd generation (Sandy Bridge), AMD FX or newer processor.");
    return 0;
}
static const char *renderer_settings_file;
static int system_usable(char *cause, size_t cause_size, char *advice, size_t advice_size) {
    return cpu_usable(cause,cause_size,advice,advice_size) && osl_check_renderer(renderer_settings_file,cause,cause_size,advice,advice_size);
}
/* OSL_EMULATE_LZCNT=1 (test): the LZCNT rewrite also on a host that has LZCNT. */
static int lzcnt_forced(void) {
    const char *value=getenv("OSL_EMULATE_LZCNT");
    return value && value[0] && value[0]!='0';
}
/* The first emulated instruction, then a running count every 2^22. */
static void note_isa_emulated(uint64_t offset) {
    static long long count;
    const long long n=__atomic_add_fetch(&count,1,__ATOMIC_RELAXED);
    if (n==1) printf("ISA: first MOVBE/BMI1 instruction emulated at guest offset 0x%" PRIx64 "\n",offset);
    else if (!(n&((1<<22)-1))) printf("ISA: %lld emulated instructions, latest at guest offset 0x%" PRIx64 "\n",n,offset);
}
#ifdef _WIN32
static void describe_address(char *out, size_t size, uintptr_t address) {
    HMODULE module=NULL;
    char name[MAX_PATH]="?";
    if (image && address-(uintptr_t)image<0x20000000) { snprintf(out,size,"guest offset 0x%" PRIxPTR,address-(uintptr_t)image); return; }
    uint64_t site=0;
    if (runtime_redzone_site(address,&site)) { snprintf(out,size,"guest offset 0x%" PRIx64 " (moved access)",site); return; }
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)address,&module) && module) {
        GetModuleFileNameA(module,name,sizeof(name));
        const char *base=strrchr(name,'\\');
        snprintf(out,size,"%s+0x%" PRIxPTR,base ? base+1 : name,address-(uintptr_t)module);
        return;
    }
    snprintf(out,size,"%p",(void *)address);
}
static int guest_location(uintptr_t address, uint64_t *offset, int *moved) {
    *moved=0;
    if (image && address-(uintptr_t)image<0x20000000) { *offset=address-(uintptr_t)image; return 1; }
    return *moved=runtime_redzone_site(address,offset);
}
static int fatal_reported;
static LONG fatal_exception(EXCEPTION_POINTERS *info, const char *reason) {
    if (__atomic_exchange_n(&fatal_reported,1,__ATOMIC_ACQ_REL)) { Sleep(INFINITE); }
    runtime_log_mark_crash();
    const EXCEPTION_RECORD *record=info->ExceptionRecord;
    const CONTEXT *c=info->ContextRecord;
    char where[MAX_PATH+64];
    static char header[4096];
    CrashReport crash={0};
    crash.event="Windows unhandled exception";
    crash.reason=reason;
    crash.version=OSL_VERSION_STRING;
    crash.game_build=crash_game_build;
    crash.uptime_ms=monotonic_ms()-start_ms;
    crash.code=record->ExceptionCode;
    crash.flags=record->ExceptionFlags;
    crash.address=(uintptr_t)record->ExceptionAddress;
    describe_address(where,sizeof(where),(uintptr_t)record->ExceptionAddress);
    crash.location=where;
    crash.parameter_count=record->NumberParameters;
    for (DWORD i=0;i<record->NumberParameters && i<CRASH_REPORT_MAX_PARAMETERS;++i) crash.parameters[i]=record->ExceptionInformation[i];
    crash.thread_id=GetCurrentThreadId();
    crash.process_id=GetCurrentProcessId();
    crash_report_format(&crash,header,sizeof(header));
    fputs(header,stderr);
    fprintf(stderr,"  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\n  rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx\n",
            c->Rax,c->Rbx,c->Rcx,c->Rdx,c->Rsi,c->Rdi,c->Rbp,c->Rsp);
    if (record->ExceptionCode==EXCEPTION_ILLEGAL_INSTRUCTION) {
        unsigned char bytes[16];
        SIZE_T got=0;
        if (ReadProcessMemory(GetCurrentProcess(),(void *)c->Rip,bytes,sizeof(bytes),&got) && got==sizeof(bytes)) {
            char hex[sizeof(bytes)*3+1];
            for (size_t i=0;i<sizeof(bytes);++i) snprintf(hex+3*i,4,"%02x ",bytes[i]);
            fprintf(stderr,"  instruction bytes: %s\n",hex);
        }
    }
    if (gpu_enabled) {
        oslgpu_note_fatal_fault();
        oslgpu_dump_guest_writes(info);
    }
    /* Host frames from the unwind tables (optimized host code and system libraries keep no frame
     * pointers). Guest code has none: the walk stops there and the rbp chain below follows it. */
    {
        CONTEXT unwound=*c;
        ULONG_PTR stack_low=0, stack_high=0;
        GetCurrentThreadStackLimits(&stack_low,&stack_high);
        for (int depth=0; depth<40; ++depth) {
            const uintptr_t rip=(uintptr_t)unwound.Rip;
            const int guest=(image && rip-(uintptr_t)image<0x20000000) || runtime_redzone_site(rip,NULL);
            if (unwound.Rsp<stack_low || unwound.Rsp>=stack_high) break;
            if (guest && !depth) break;
            describe_address(where,sizeof(where),rip);
            fprintf(stderr,"  host #%d %s\n",depth,where);
            if (guest) break;
            DWORD64 module_base=0;
            PRUNTIME_FUNCTION function=RtlLookupFunctionEntry(unwound.Rip,&module_base,NULL);
            if (!function) {
                if (depth) break;
                /* A leaf function: its return address is on top of the stack. */
                DWORD64 ret=0; SIZE_T got=0;
                if (!ReadProcessMemory(GetCurrentProcess(),(void *)(uintptr_t)unwound.Rsp,&ret,sizeof(ret),&got) || got!=sizeof(ret)) break;
                unwound.Rip=ret; unwound.Rsp+=8;
                continue;
            }
            PVOID handler_data=NULL; DWORD64 establisher=0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER,module_base,unwound.Rip,function,&unwound,&handler_data,&establisher,NULL);
            if (!unwound.Rip) break;
        }
    }
    /* Top stack words: after a call through a null pointer [rsp] is the caller's return address. */
    uintptr_t words[8];
    SIZE_T read=0;
    if (ReadProcessMemory(GetCurrentProcess(),(void *)c->Rsp,words,sizeof(words),&read) && read==sizeof(words))
        for (int i=0;i<8;++i) {
            describe_address(where,sizeof(where),words[i]);
            fprintf(stderr,"  [rsp+%02x] %016llx %s\n",i*8,(unsigned long long)words[i],where);
        }
    /* rbp chain (guest and host code keep frame pointers). */
    uintptr_t rbp=(uintptr_t)c->Rbp;
    for (int depth=0; depth<24 && rbp; ++depth) {
        uintptr_t frame[2];
        SIZE_T got=0;
        if (!ReadProcessMemory(GetCurrentProcess(),(void *)rbp,frame,sizeof(frame),&got) || got!=sizeof(frame) || frame[0]<=rbp) break;
        describe_address(where,sizeof(where),frame[1]);
        fprintf(stderr,"  #%d %s\n",depth,where);
        rbp=frame[0];
    }
    fputs(CRASH_REPORT_RULE,stderr);
    runtime_log_flush();
    TerminateProcess(GetCurrentProcess(),3);
    return EXCEPTION_CONTINUE_SEARCH;
}
static LONG CALLBACK vectored_fault(EXCEPTION_POINTERS *info) {
    const EXCEPTION_RECORD *record=info->ExceptionRecord;
    DWORD code=record->ExceptionCode;
    if (code==EXCEPTION_ACCESS_VIOLATION && record->NumberParameters>=2) {
        /* GPU page tracking (write-protected guest pages) is resolved first, except during a
         * speculative read: resolving a GPU page can wait for the GPU thread, which may wait for a
         * lock the reading worker holds. That fault takes the recovery path below. */
        if (gpu_enabled && !runtime_fault_recover) {
            /* The GPU handlers may fault on another tracked page a level or two deep; a bug there
             * would recurse until the stack runs out (a silent freeze). */
            static __thread int handler_depth;
            if (handler_depth>=8) return fatal_exception(info,"the GPU fault handler faulted inside itself 8 levels deep");
            ++handler_depth;
            const int handled=oslgpu_handle_fault(info,(void *)record->ExceptionInformation[1]);
            --handler_depth;
            if (handled) {
                runtime_redzone_after_fault(info->ContextRecord);
                return EXCEPTION_CONTINUE_EXECUTION;
            }
        }
        if (runtime_fault_recover) {
            /* A speculative guest memory read (GPU draw preparation) faulted: the thread resumes
             * in osl_longjmp, outside the exception dispatcher, back at its recovery point. */
            unsigned long long *buffer=*runtime_fault_recover;
            runtime_fault_recover=NULL;
            CONTEXT *c=info->ContextRecord;
            c->Rsp=((c->Rsp-128)&~(DWORD64)15)-40;
            c->Rcx=(DWORD64)(uintptr_t)buffer;
            c->Rdx=1;
            c->Rip=(DWORD64)(uintptr_t)osl_longjmp;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (code==EXCEPTION_ILLEGAL_INSTRUCTION) {
        /* Hosts without MOVBE or BMI1 trap at the game's uses; LZCNT does not trap, lzcnt_compat rewrites it at load. */
        CONTEXT *c=info->ContextRecord;
        uint64_t offset;
        int moved;
        if (guest_location((uintptr_t)c->Rip,&offset,&moved)) {
            _Static_assert(offsetof(CONTEXT,R15)-offsetof(CONTEXT,Rax)==15*sizeof(DWORD64),"CONTEXT register order");
            uint64_t flags=c->EFlags;
            size_t length=isa_emulate((const uint8_t *)(uintptr_t)c->Rip,c->Rip,&c->Rax,&flags);
            if (length) {
                note_isa_emulated(offset);
                c->EFlags=(DWORD)flags;
                c->Rip+=length;
                return EXCEPTION_CONTINUE_EXECUTION;
            }
        }
    }
    if (code==EXCEPTION_ACCESS_VIOLATION || code==EXCEPTION_ILLEGAL_INSTRUCTION || code==EXCEPTION_PRIV_INSTRUCTION ||
        code==EXCEPTION_STACK_OVERFLOW || code==EXCEPTION_INT_DIVIDE_BY_ZERO || code==EXCEPTION_DATATYPE_MISALIGNMENT) {
        /* Faults in guest code, the loader or the runtime end the process with a report; drivers
         * and system libraries may handle their own exceptions. */
        uintptr_t rip=(uintptr_t)info->ContextRecord->Rip;
        HMODULE self=GetModuleHandleA(NULL), module=NULL;
        int ours=(image && rip-(uintptr_t)image<0x20000000) ||
                 (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)rip,&module) && module==self) ||
                 !module;
        if (ours) return fatal_exception(info,NULL);
    }
    /* OSL_STRICT_HANDLES=1: a closed or invalid handle used anywhere is reported (diagnostics). */
    if (code==0xC0000008 /* STATUS_INVALID_HANDLE */) return fatal_exception(info,NULL);
    return EXCEPTION_CONTINUE_SEARCH;
}
static LONG WINAPI unhandled_fault(EXCEPTION_POINTERS *info) { return fatal_exception(info,NULL); }
/* abort() (an uncaught C++ exception, a failed library check), the C runtime's invalid-parameter
 * check and a pure virtual call end the process with 0xC0000409, which no exception handler sees:
 * the same report as a crash, from here. */
static void report_runtime_check(const char *why) {
    CONTEXT context;
    EXCEPTION_RECORD record;
    memset(&context,0,sizeof(context));
    memset(&record,0,sizeof(record));
    RtlCaptureContext(&context);
    record.ExceptionCode=0xC0000409;
    record.ExceptionAddress=(PVOID)(uintptr_t)context.Rip;
    EXCEPTION_POINTERS pointers={&record,&context};
    fatal_exception(&pointers,why);
}
static void on_abort(int signal_number) {
    (void)signal_number;
    report_runtime_check("abort() was called (an uncaught C++ exception or a failed library check)");
}
static void on_pure_call(void) { report_runtime_check("a pure virtual function was called"); }
/* Guest code reads its TCB with `mov rax, gs:[0]` (the boot image builder rewrote fs:[0]); on Windows
 * the displacement becomes the TEB TLS slot that holds the guest TCB (runtime_thread.c). */
uint32_t runtime_thread_tcb_offset(void);
static uint64_t patch_tcb_loads(const Segment *segments, uint64_t count) {
    static const unsigned char load[]={0x65,0x48,0x8b,0x04,0x25,0,0,0,0};
    uint32_t displacement=runtime_thread_tcb_offset();
    uint64_t patched=0;
    for (uint64_t s=0;s<count;++s) {
        if (!(segments[s].flags&1) || segments[s].size<sizeof(load)) continue;
        unsigned char *at=image+segments[s].address, *end=at+segments[s].size-sizeof(load);
        for (; at<=end; ++at)
            if (at[0]==0x65 && !memcmp(at,load,sizeof(load))) { memcpy(at+5,&displacement,4); ++patched; at+=sizeof(load)-1; }
    }
    return patched;
}
#endif
/* The stubs need executable bytes after the code: the last page of the code's mapping. */
static void apply_skip_intro(const OslGameBuild *build, const Segment *segments, uint64_t count, uint64_t size) {
    const OslSkipIntroSites *sites=build ? build->skip_intro : NULL;
    uint64_t code_end=0;
    for (uint64_t i=0;sites && i<count;++i) {
        const uint64_t end=segments[i].address+round_page(segments[i].size);
        if ((segments[i].flags&1) && sites->stubs>=segments[i].address && sites->stubs<end && end<=size) code_end=end;
    }
    char error[320]="";
    if (!code_end || !osl_apply_skip_intro(image,code_end,sites,(uint64_t)(uintptr_t)osl_skip_intro_claim,error,sizeof(error))) {
        printf("Skip intro: unavailable for this game build%s%s\n",error[0] ? ": " : "",error);
        return;
    }
    osl_skip_intro_arm();
}
static void apply_unlock_bookshelf(const OslGameBuild *build, unsigned char *stubs, size_t stub_bytes, uint64_t size) {
    char error[320]="";
    if (!build || !build->bookshelf ||
        !osl_apply_bookshelf(image,size,build->bookshelf,stubs,stub_bytes,error,sizeof(error))) {
        printf("Unlock Bookshelf: unavailable for this game build%s%s\n",error[0] ? ": " : "",error);
        return;
    }
    protect(stubs,stub_bytes,5);
}
static void apply_title_menu_exit(const char *app0, const char *image_dir, unsigned char *stubs, uint64_t stub_offset,
                                  size_t stub_bytes, uint64_t size) {
    char error[320]="";
    /* The row order and the label are in the title files: without their update the row would show INSTALL. */
    if (!osl_title_exit_assets_ready(app0,image_dir,error,sizeof(error))) {
        printf("Title menu Exit Game: unavailable: %s\n",error);
        return;
    }
    osl_title_menu_exit_set_host(runtime_exit_clean);
    if (!osl_apply_title_menu_exit(image,size,stub_offset,stub_bytes,(uint64_t)(uintptr_t)osl_title_menu_exit_request,error,sizeof(error))) {
        printf("Title menu Exit Game: unavailable: %s\n",error);
        return;
    }
    protect(stubs,stub_bytes,5);
    puts("Title menu Exit Game: installed");
}
static void apply_evade_buttons(int known_build, uint64_t size) {
    char error[160]="not a supported game build";
    if (known_build && osl_apply_evade_buttons(image,size,error,sizeof(error)))
        puts("Button Config: Refined's Evade also takes the face buttons");
    else
        printf("Button Config: Refined's Evade keeps L1, R1, L2 and R2 only: %s\n",error);
}
/* Only the eboot's own code is searched: the bundled modules are linked after it. */
static unsigned install_cheats(const char *settings_file, int known_build, const Segment *segments, uint64_t count,
                               uint64_t size, unsigned char *stubs, unsigned char *flags) {
    const unsigned saved = osl_cheats_enabled(settings_file);
    char summary[256];
    osl_cheat_summary(saved, summary, sizeof(summary));
    printf("Cheats: %s\n", summary);
    const int experience = osl_experience_multiplier_saved(settings_file);
    printf("Cheats: %s %s\n", osl_experience_multiplier.label, osl_experience_label(experience));
    runtime_cheats_start(saved);
    runtime_experience_start(experience);
    volatile uint8_t *experience_flag = flags + OSL_CHEAT_COUNT;
    if (!known_build) {
        runtime_cheats_set_available(0, flags);
        runtime_experience_set_available(0, experience_flag);
        puts("Cheats: unavailable: not a supported game build");
        return 0;
    }
    uint64_t eboot_end = size;
    for (uint64_t m = 0; m < module_count; ++m)
        if (modules[m].base < eboot_end) eboot_end = modules[m].base;
    OslCodeRange ranges[64];
    size_t range_count = 0;
    for (uint64_t i = 0; i < count && range_count < sizeof(ranges) / sizeof(*ranges); ++i)
        if ((segments[i].flags & 1) && segments[i].address < eboot_end) {
            const uint64_t end = segments[i].address + segments[i].size;
            ranges[range_count++] = (OslCodeRange){segments[i].address, end < eboot_end ? end : eboot_end};
        }
    OslCheatScan scans[OSL_ENGINE_COUNT][OSL_CHEAT_COUNT];
    unsigned hooked[OSL_ENGINE_COUNT];
    const unsigned available = osl_install_cheats_engines(image, size, ranges, range_count, stubs, OSL_CHEAT_STUBS_BYTES, flags,
                                                          scans[OSL_ENGINE_REFINED], scans[OSL_ENGINE_CLASSIC], hooked);
    runtime_cheats_set_available(available, flags);
    for (int e = 0; e < OSL_ENGINE_COUNT; ++e)
        for (int c = 0; c < OSL_CHEAT_COUNT; ++c)
            if (scans[e][c].state == OSL_CHEAT_INHERENT)
                printf("Cheats: %s in %s: %s (%s)\n", osl_cheats[c].label, osl_engine_name((OslEngine)e),
                       osl_cheat_state_name(scans[e][c].state), scans[e][c].reason);
            else if (!(hooked[e] & osl_cheat_bit((OslCheat)c)))
                printf("Cheats: %s unavailable in %s (%s): %s\n", osl_cheats[c].label, osl_engine_name((OslEngine)e),
                       osl_cheat_state_name(scans[e][c].state), scans[e][c].reason);
    OslCheatScan experience_scans[OSL_ENGINE_COUNT];
    const unsigned experience_hooked = osl_install_experience_engines(image, size, ranges, range_count,
                                                                      stubs + OSL_CHEAT_STUBS_BYTES, OSL_EXPERIENCE_STUBS_BYTES,
                                                                      flags + OSL_CHEAT_COUNT, &experience_scans[OSL_ENGINE_REFINED],
                                                                      &experience_scans[OSL_ENGINE_CLASSIC]);
    runtime_experience_set_available(experience_hooked != 0, experience_flag);
    for (int e = 0; e < OSL_ENGINE_COUNT; ++e)
        if (!(experience_hooked & (1u << e)))
            printf("Cheats: %s unavailable in %s (%s): %s\n", osl_experience_multiplier.label, osl_engine_name((OslEngine)e),
                   osl_cheat_state_name(experience_scans[e].state), experience_scans[e].reason);
    return available || experience_hooked;
}
#ifndef _WIN32
static void fault(int sig, siginfo_t *info, void *context) {
    /* GPU page tracking (write-protected guest pages) is resolved first, except during a speculative
     * read (see vectored_fault). */
    if (gpu_enabled && sig == SIGSEGV && !runtime_fault_recover && oslgpu_handle_fault(context, info->si_addr)) return;
    /* A speculative guest memory read (runtime_memory.c) failed: resume its recovery point. */
    if ((sig == SIGSEGV || sig == SIGBUS) && runtime_fault_recover) {
        sigjmp_buf *recover = runtime_fault_recover;
        runtime_fault_recover = NULL;
        sigset_t unblock;
        sigemptyset(&unblock);
        sigaddset(&unblock, sig);
        pthread_sigmask(SIG_UNBLOCK, &unblock, NULL);
        siglongjmp(*recover, 1);
    }
    if (sig == SIGILL) {
        static const int order[16] = {REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI, REG_RDI,
                                      REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15};
        ucontext_t *state = context;
        uint64_t gpr[16];
        for (int i = 0; i < 16; ++i) gpr[i] = (uint64_t)state->uc_mcontext.gregs[order[i]];
        uint64_t at = (uint64_t)state->uc_mcontext.gregs[REG_RIP], flags = (uint64_t)state->uc_mcontext.gregs[REG_EFL];
        size_t length = at - (uintptr_t)image < 0x20000000 ? isa_emulate((const uint8_t *)(uintptr_t)at, at, gpr, &flags) : 0;
        if (length) {
            note_isa_emulated(at - (uintptr_t)image);
            for (int i = 0; i < 16; ++i) state->uc_mcontext.gregs[order[i]] = (greg_t)gpr[i];
            state->uc_mcontext.gregs[REG_EFL] = (greg_t)flags;
            state->uc_mcontext.gregs[REG_RIP] = (greg_t)(at + length);
            return;
        }
    }
    runtime_log_mark_crash();
    /* The process is terminating: dladdr/snprintf are acceptable here. */
    ucontext_t *uc = context;
    uintptr_t rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    char line[512], location[384] = "unknown";
    Dl_info where;
    if (rip - (uintptr_t)image < 0x10000000)
        snprintf(location, sizeof(location), "guest offset 0x%lx", (unsigned long)(rip - (uintptr_t)image));
    else if (dladdr((void *)rip, &where) && where.dli_fname)
        snprintf(location, sizeof(location), "%s+0x%lx (%s)", where.dli_fname,
                 (unsigned long)(rip - (uintptr_t)where.dli_fbase), where.dli_sname ? where.dli_sname : "?");
    static char header[4096];
    CrashReport crash = {0};
    crash.event = "Linux fatal signal";
    crash.version = OSL_VERSION_STRING;
    crash.game_build = crash_game_build;
    crash.uptime_ms = monotonic_ms() - start_ms;
    crash.signal = sig;
    crash.signal_code = info->si_code;
    crash.address = rip;
    crash.location = location;
    crash.has_referenced_address = sig != SIGABRT;
    crash.referenced_address = (uintptr_t)info->si_addr;
    crash.thread_id = (uint64_t)gettid();
    crash.process_id = (uint64_t)getpid();
    { ssize_t written_=write(2, header, crash_report_format(&crash, header, sizeof(header))); (void)written_; }
    if (sig == SIGILL) {
        for (int i = 0; i < 16; ++i) snprintf(line + 3 * i, 4, "%02x ", ((const unsigned char *)rip)[i]);
        strcat(line, "\n");
        { ssize_t written_=write(2, "  instruction bytes: ", 21); (void)written_; }
        { ssize_t written_=write(2, line, strlen(line)); (void)written_; }
    }
    if (gpu_enabled) {
        oslgpu_note_fatal_fault();
        oslgpu_dump_guest_writes(context);
    }
    /* Host call chain (frames with unwind info; guest frames end it). */
    void *frames[32];
    int depth = backtrace(frames, 32);
    for (int i = 2; i < depth; ++i) {
        if (dladdr(frames[i], &where) && where.dli_fname)
            snprintf(line, sizeof(line), "  #%d %s+0x%lx (%s)\n", i, where.dli_fname,
                     (unsigned long)((uintptr_t)frames[i] - (uintptr_t)where.dli_fbase), where.dli_sname ? where.dli_sname : "?");
        else
            snprintf(line, sizeof(line), "  #%d %p\n", i, frames[i]);
        ssize_t written_=write(2, line, strlen(line)); (void)written_;
    }
    { ssize_t written_=write(2, CRASH_REPORT_RULE, sizeof(CRASH_REPORT_RULE) - 1); (void)written_; }
    runtime_log_flush();
    _exit(128 + sig);
}
#endif
#ifndef _WIN32
/* Watchdog: dump RIP and the rbp frame chain of every thread (guest offsets
 * when inside the image). Reads use process_vm_readv so bad frames cannot fault. */
static uintptr_t exe_base;
static void write_hex(char *out, uint64_t v) {
    const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) out[i] = digits[(v >> (60 - i * 4)) & 15];
}
static void dump_frames(ucontext_t *uc) {
    char line[] = "  tid=0000000000000000 rip=0000000000000000 image-relative=0000000000000000 host-relative=0000000000000000\n";
    uintptr_t rip=(uintptr_t)uc->uc_mcontext.gregs[REG_RIP], rbp=(uintptr_t)uc->uc_mcontext.gregs[REG_RBP];
    uint64_t tid=(uint64_t)gettid();
    /* First argument register: the lock address when a thread waits on a futex. */
    char arg[]="  tid=0000000000000000 rdi=0000000000000000\n";
    write_hex(arg+6,tid); write_hex(arg+27,(uint64_t)uc->uc_mcontext.gregs[REG_RDI]);
    { ssize_t written_=write(2,arg,sizeof(arg)-1); (void)written_; }
    for (int depth=0; depth<24; ++depth) {
        write_hex(line+6,tid); write_hex(line+27,rip); write_hex(line+59,rip-(uintptr_t)image); write_hex(line+90,rip-exe_base);
        { ssize_t written_=write(2,line,sizeof(line)-1); (void)written_; }
        uintptr_t frame[2];
        struct iovec local={frame,sizeof(frame)}, remote={(void *)rbp,sizeof(frame)};
        if (!rbp || process_vm_readv(getpid(),&local,1,&remote,1,0)!=(ssize_t)sizeof(frame)) break;
        if (frame[0]<=rbp) break;
        rbp=frame[0]; rip=frame[1];
    }
}
static void thread_dump(int sig, siginfo_t *info, void *context) { (void)sig; (void)info; dump_frames(context); }
static void watchdog(int sig, siginfo_t *info, void *context) {
    (void)info;
    runtime_log_mark_crash();
    const char head[]="STOP: watchdog timeout; thread stacks:\n";
    { ssize_t written_=write(2,head,sizeof(head)-1); (void)written_; }
    dump_frames(context);
    int dir=open("/proc/self/task",O_RDONLY|O_DIRECTORY);
    char buffer[4096];
    long n;
    pid_t self=gettid();
    while (dir>=0 && (n=syscall(SYS_getdents64,dir,buffer,sizeof(buffer)))>0)
        for (long at=0; at<n;) {
            struct { uint64_t ino; int64_t off; unsigned short reclen; unsigned char type; char name[]; } *d=(void *)(buffer+at);
            pid_t tid=(pid_t)strtol(d->name,NULL,10);
            if (tid>0 && tid!=self) { syscall(SYS_tgkill,getpid(),tid,SIGUSR2); usleep(20000); }
            at+=d->reclen;
        }
    usleep(100000);
    runtime_log_flush();
    _exit(128 + sig);
}
#endif
/* param.sfo lookup: string or integer value of key, 0 when absent. */
static int sfo_value(const char *path, const char *key, char *text, size_t text_size, uint32_t *number) {
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    unsigned char data[65536];
    size_t n=fread(data,1,sizeof(data),f); fclose(f);
    if (n<20 || memcmp(data,"\0PSF",4)) return 0;
    uint32_t keys, values, count;
    memcpy(&keys,data+8,4); memcpy(&values,data+12,4); memcpy(&count,data+16,4);
    for (uint32_t i=0;i<count && 20+i*16+16<=n;++i) {
        const unsigned char *e=data+20+i*16;
        uint16_t key_offset, format; uint32_t length, offset;
        memcpy(&key_offset,e,2); memcpy(&format,e+2,2); memcpy(&length,e+4,4); memcpy(&offset,e+12,4);
        if (keys+key_offset>=n || values+offset+length>n || strcmp((const char *)data+keys+key_offset,key)) continue;
        if (format==0x0404 && number && length>=4) { memcpy(number,data+values+offset,4); return 1; }
        if (text && text_size) {
            size_t copy=length<text_size-1 ? length : text_size-1;
            memcpy(text,data+values+offset,copy); text[copy]=0;
        }
        return 1;
    }
    return 0;
}
static int mapped(Segment *segments, uint64_t count, uint64_t address, uint64_t bytes) {
    for (uint64_t i = 0; i < count; ++i)
        if (address >= segments[i].address && bytes <= segments[i].size &&
            address - segments[i].address <= segments[i].size - bytes) return 1;
    return 0;
}
/* The localized visual entries of the translation, grouped by archive, reported by the runtime when first read. */
static void install_visual_watches(void) {
    size_t count=0;
    const OslVisualWatch *watches=osl_text_visual_watches(&count);
    RuntimeFileWatch *items=calloc(count ? count : 1,sizeof(*items));
    unsigned char *done=calloc(count ? count : 1,1);
    for (size_t i=0;items && done && i<count;++i) {
        if (done[i]) continue;
        size_t n=0;
        for (size_t k=i;k<count;++k) {
            if (done[k] || strcmp(watches[k].archive,watches[i].archive)) continue;
            items[n++]=(RuntimeFileWatch){watches[k].offset,watches[k].size,watches[k].entry,watches[k].kind};
            done[k]=1;
        }
        char guest[300];
        snprintf(guest,sizeof(guest),"/app0/%s",watches[i].archive);
        runtime_file_watch(guest,watches[i].archive,watches[i].source,items,n);
    }
    free(items);
    free(done);
}
/* A port-side Menu & Subtitles language: the slot's archives served with the translated text; the files on disk are
 * never written, and an archive that cannot be overlaid keeps its own text. */
static void install_text_translation(const char *settings_file, const char *image_dir, const char *app0) {
    size_t count=0;
    const OslArchiveOverlay *overlays=osl_text_translation(settings_file,image_dir,app0,&count);
    for (size_t i=0;i<count;++i) {
        char guest[300];
        snprintf(guest,sizeof(guest),"/app0/%s",overlays[i].archive);
        RuntimeFilePatch *table=calloc(overlays[i].count ? overlays[i].count : 1,sizeof(*table));
        for (size_t k=0;table && k<overlays[i].count;++k)
            table[k]=(RuntimeFilePatch){overlays[i].patches[k].offset,overlays[i].patches[k].size,overlays[i].patches[k].data};
        if (!table || runtime_file_overlay(guest,overlays[i].length,table,overlays[i].count))
            printf("Menu & Subtitles: %s could not be overlaid, it keeps its own text and button prompts\n",overlays[i].archive);
        free(table);
    }
    install_visual_watches();
}
/* The letters the Portuguese (Brazil) text needs, added to the fonts' glyph tables once the image is relocated. */
static void install_text_glyphs(uint8_t *image, size_t size) {
    size_t count=0, sjis_count=0;
    const OslSjisPatch *sjis=NULL;
    const OslGlyphPatch *patches=osl_text_glyph_patches(&count,&sjis,&sjis_count);
    if (!count && !sjis_count) return;
    char detail[200];
    if (text_glyphs_install(image,size,patches,count,sjis,sjis_count,detail,sizeof(detail)))
        printf("Menu & Subtitles: glyph table: %s\n",detail);
    else
        printf("Menu & Subtitles: glyph table not changed: %s; letters it lacks will not show\n",detail);
}
/* The verb beside the button icon in the game's prompts (tutorial footers), a table in the executable itself. */
static void install_prompt_word(uint8_t *image, size_t size) {
    const char *word=osl_text_prompt_word();
    if (!word) return;
    char detail[200];
    if (text_prompt_install(image,size,word,detail,sizeof(detail)))
        printf("Menu & Subtitles: button prompt: %s\n",detail);
    else
        printf("Menu & Subtitles: button prompt not changed: %s\n",detail);
}
static const char *command_line(int argc, char **argv) {
#ifdef _WIN32
    (void)argc; (void)argv;
    return GetCommandLineA();
#else
    static char line[4096];
    size_t used=0;
    for (int i=0;i<argc && used<sizeof(line)-1;++i)
        used+=(size_t)snprintf(line+used,sizeof(line)-used,"%s%s",i ? " " : "",argv[i]);
    return line;
#endif
}
#ifdef _WIN32
#define LAUNCHER_RENDERER_NAMES "auto|software|direct3d11"
#else
#define LAUNCHER_RENDERER_NAMES "auto|software"
#endif

int main(int argc, char **argv) {
    start_ms = monotonic_ms();
    setvbuf(stdout, NULL, _IONBF, 0);
    /* tools\build.ps1: the launcher's boot image builder on a prepared game folder, without starting anything. */
    if (argc == 4 && !strcmp(argv[1], "--prepare-image")) {
        char error[1024];
        if (osl_build_boot_image(argv[2], argv[3], error, sizeof(error))) {
            fprintf(stderr, "Boot image failed: %s\n", error);
            return 1;
        }
        printf("Boot image written to %s\n", argv[3]);
        return 0;
    }
    /* Headless installation from the player's package: the launcher's installer, with progress on stdout. */
    if (argc == 3 && !strcmp(argv[1], "--install")) {
        static OslPaths paths;
        const OslPathRequest request={NULL,NULL,NULL,NULL};
        if (!osl_resolve_paths(&request,&paths)) {
            fprintf(stderr, "Install failed: cannot locate the game folders\n");
            return 1;
        }
        char detail[1024] = "";
        if (osl_install_game(argv[2], paths.app0, paths.image_dir, detail, sizeof(detail))) {
            fprintf(stderr, "Install failed: %s\n", detail);
            return 1;
        }
        printf("Ready: %s\n", paths.app0);
        return 0;
    }
    /* Headless installation check: the launcher's readiness check, without a window or the game. */
    if (argc == 4 && !strcmp(argv[1], "--check-game")) {
        char detail[1024] = "";
        if (!osl_check_game(argv[2], argv[3], detail, sizeof(detail))) {
            fprintf(stderr, "Game files: not ready: %s\n", detail);
            return 1;
        }
        OslGameBuild build = {0};
        if (osl_game_build(argv[3], &build)) printf("Game files: ready: %s\n", build.label);
        else printf("Game files: ready\n");
        return 0;
    }
#ifndef _WIN32
    /* Keep host heap objects handed to the guest (thread handles, TLS) in the
       non-PIE brk heap, i.e. below 1 TiB: the guest packs pointers into 40 bits. */
    mallopt(M_ARENA_MAX,1);
    mallopt(M_MMAP_THRESHOLD,32*1024*1024);
#endif
    /* The PS4 user range must stay free of host allocations (GPU driver, heaps). */
    runtime_memory_reserve();
#ifdef _WIN32
    /* The guest TCB needs one of the 64 TEB TLS slots before DLLs (Vulkan drivers) take them. */
    runtime_thread_tcb_offset();
#endif
    int cpu_only = 0, strict_imports = 0, check_imports = 0;
    unsigned timeout_seconds = 0;
    int skip_launcher = 0, force_launcher = 0, keep_log = 0;
    const char *boot=NULL, *app0=NULL, *user_dir=NULL, *logs_dir=NULL, *log_file=NULL, *launcher_renderer=NULL;
    int first_option = 1;
    if (argc > 1 && strncmp(argv[1], "--", 2)) { boot = argv[1]; first_option = 2; }
    for (int i = first_option; i < argc; ++i) {
        if (!strcmp(argv[i], "--cpu-only")) cpu_only = 1;
        else if (!strcmp(argv[i], "--strict-imports")) strict_imports = 1;
        else if (!strcmp(argv[i], "--check-imports")) check_imports = 1;
        else if (!strcmp(argv[i], "--app0") && i+1<argc) app0=argv[++i];
        else if (!strcmp(argv[i], "--user") && i+1<argc) user_dir=argv[++i];
        else if (!strcmp(argv[i], "--logs") && i+1<argc) logs_dir=argv[++i];
        else if (!strcmp(argv[i], "--log") && i+1<argc) log_file=argv[++i];
        else if (!strcmp(argv[i], "--osl-skip-launcher")) skip_launcher = 1;
        else if (!strcmp(argv[i], "--launcher")) force_launcher = 1;
        else if (!strcmp(argv[i], "--keep-log")) keep_log = 1;
        else if (!strcmp(argv[i], "--launcher-renderer")) {
            if (i+1>=argc || !osl_launcher_renderer_known(argv[i+1])) {
                fprintf(stderr, "--launcher-renderer needs one of: %s\n", LAUNCHER_RENDERER_NAMES);
                return 1;
            }
            launcher_renderer=argv[++i];
        }
        else if (!strcmp(argv[i], "--timeout") && i+1<argc) timeout_seconds=(unsigned)strtoul(argv[++i],NULL,10);
        else {
            fprintf(stderr, "Unknown option: %s\nUsage: %s [boot.bin] [--cpu-only] [--strict-imports] [--check-imports] [--app0 dir] [--user dir] [--logs dir] [--log file] [--osl-skip-launcher] [--launcher] [--keep-log] [--launcher-renderer %s] [--timeout seconds]\n", argv[i], argv[0], LAUNCHER_RENDERER_NAMES);
            return 1;
        }
    }
    static OslPaths paths;
    const OslPathRequest request={boot,app0,user_dir,logs_dir};
    if (!osl_resolve_paths(&request,&paths)) fail("cannot locate the game folders");
    boot=paths.boot; app0=paths.app0; user_dir=paths.user_dir;
    static char settings_file[4200];
    snprintf(settings_file,sizeof(settings_file),"%s/osl.ini",user_dir);
    char log_path[4200]="";
    static char log_folder[4200];
    snprintf(log_folder,sizeof(log_folder),"%s",paths.logs_dir);
    if (runtime_log_start(paths.logs_dir,log_file,log_path,sizeof(log_path))) {
#ifdef _WIN32
        log_started=1;
#endif
        time_t now=time(NULL);
        char stamp[32];
        strftime(stamp,sizeof(stamp),"%Y-%m-%dT%H:%M:%S",localtime(&now));
        printf("[run] %s\n[run] %s\n[run] log %s\n[run] prepared root %s\n",stamp,command_line(argc,argv),log_path,app0);
        log_host();
        atexit(runtime_log_flush);
        runtime_log_set_detailed(osl_detailed_logging(settings_file));
        if (keep_log) runtime_log_keep();
        runtime_log_install_cleanup();
        if (!osl_logs_directory(paths.logs_dir,log_path,log_folder,sizeof(log_folder)))
            snprintf(log_folder,sizeof(log_folder),"%s",paths.logs_dir);
    } else {
        log_path[0]=0;
        fprintf(stderr,"Cannot create the log %s\n",log_file ? log_file : paths.logs_dir);
    }
#ifdef _WIN32
    AddVectoredExceptionHandler(1, vectored_fault);
    SetUnhandledExceptionFilter(unhandled_fault);
#endif
    log_cpu();
    if (!cpu_only && !check_imports) {
        renderer_settings_file=settings_file;
        OslLauncherConfig launcher={app0,paths.image_dir,user_dir,settings_file,log_folder,skip_launcher,force_launcher,system_usable,log_path[0] ? log_path : NULL,launcher_renderer};
        OslLauncherResult launched=osl_launcher_run(&launcher);
        runtime_log_set_detailed(osl_detailed_logging(settings_file));
        if (launched==OSL_LAUNCHER_QUIT) { runtime_log_mark_clean_exit(); exit(0); }
        if (launched==OSL_LAUNCHER_BLOCKED) exit(1);
    }
    if (!check_imports) {
        char cause[160], advice[160], message[330];
        if (!cpu_usable(cause,sizeof(cause),advice,sizeof(advice))) {
            snprintf(message,sizeof(message),"%s %s",cause,advice);
            fail(message);
        }
    }
    if (!osl_resolve_paths(&request,&paths)) fail("cannot locate the game folders");
    boot=paths.boot; app0=paths.app0;
    OslGameBuild game_build;
    const int known_build=osl_game_build(paths.image_dir,&game_build);
    printf("OSL: game build %s\n",known_build ? game_build.label : "not a supported build");
    if (known_build) crash_game_build=game_build.label;
    render_resolution=&osl_resolutions[osl_render_resolution(settings_file,paths.image_dir)];
    aspect_ratio=&osl_aspect_ratios[osl_aspect_ratio(settings_file,paths.image_dir)];
    render_target=osl_render_target(render_resolution,aspect_ratio);
    runtime_set_language(osl_text_language(settings_file,paths.image_dir));
    osl_log_gameplay_settings(settings_file,paths.image_dir);
    runtime_pad_set_settings(settings_file);
    if (app0) {
        runtime_file_configure(app0, user_dir ? user_dir : "user");
        install_text_translation(settings_file,paths.image_dir,app0);
        char sfo[4096], id[16]="";
        snprintf(sfo,sizeof(sfo),"%s/sce_sys/param.sfo",app0);
        if (sfo_value(sfo,"INSTALL_DIR_SAVEDATA",id,sizeof(id),NULL) || sfo_value(sfo,"TITLE_ID",id,sizeof(id),NULL))
            runtime_savedata_configure(id);
        trophy_runtime_configure(app0, user_dir ? user_dir : "user");
    }
    oslgpu_register_kernel();
#ifdef _WIN32
    SYSTEM_INFO system_info; GetSystemInfo(&system_info); page_size = system_info.dwPageSize;
    signal(SIGABRT, on_abort);
    _set_purecall_handler(on_pure_call);
    if (getenv("OSL_STRICT_HANDLES")) {
        PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY strict={0};
        strict.RaiseExceptionOnInvalidHandleReference=1;
        strict.HandleExceptionsPermanentlyEnabled=1;
        if (!SetProcessMitigationPolicy(ProcessStrictHandleCheckPolicy,&strict,sizeof(strict)))
            fprintf(stderr,"OSL_STRICT_HANDLES: policy not set (%lu)\n",GetLastError());
    }
    (void)timeout_seconds; /* no watchdog on Windows */
#else
    page_size = (size_t)sysconf(_SC_PAGESIZE);
    struct sigaction sa = {0}; sa.sa_sigaction = fault; sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGILL, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL); /* abort(): an uncaught C++ exception or a failed library check */
    { void *warm[1]; (void)backtrace(warm, 1); } /* loads libgcc_s now, not in the handler */
    Dl_info self_info;
    if (dladdr((void *)main,&self_info)) exe_base=(uintptr_t)self_info.dli_fbase;
    struct sigaction dump = {0}; dump.sa_sigaction = thread_dump; dump.sa_flags = SA_SIGINFO|SA_RESTART;
    sigemptyset(&dump.sa_mask); sigaction(SIGUSR2, &dump, NULL);
    struct sigaction alarm_action = {0}; alarm_action.sa_sigaction = watchdog; alarm_action.sa_flags = SA_SIGINFO;
    sigemptyset(&alarm_action.sa_mask); sigaction(SIGALRM, &alarm_action, NULL);
    alarm(timeout_seconds); /* 0 disables the watchdog */
#endif
    FILE *f = fopen(boot, "rb");
    if (!f) fail("cannot open boot file; install the game from the launcher first");
    char magic[8];
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "OSLBOOT1", 8)) fail("bad boot file signature");
    uint64_t size = read64(f), entry = read64(f), ns = read64(f), nr = read64(f);
    import_count = read64(f);
    uint64_t capabilities = read64(f);
    if (capabilities & ~UINT64_C(1)) fail("unknown runtime capabilities");
    runtime_start(strict_imports ? 0 : capabilities);
    if (!size || size > 512*1024*1024 || entry >= size || !ns || ns > 64 || nr > 1000000 || import_count > 100000)
        fail("boot file limits exceeded");
    int native_libc=!strict_imports && (capabilities&1);
    uint64_t main_tls[4]={0};
    uint64_t nb=0,procparam=0;
    uint64_t *bindings=calloc(import_count ? import_count : 1,sizeof(*bindings));
    uint64_t *binding_kinds=calloc(import_count ? import_count : 1,sizeof(*binding_kinds));
    if (!bindings || !binding_kinds) fail("allocation failed");
    procparam=read64(f);
    for (int i=0;i<4;++i) main_tls[i]=read64(f);
    module_count=read64(f);
    if (!module_count || module_count>sizeof(modules)/sizeof(*modules)) fail("invalid module count");
    for (uint64_t m=0;m<module_count;++m) {
        LinkedModule *x=&modules[m];
        x->base=read64(f); x->size=read64(f); x->init=read64(f); x->tls_address=read64(f);
        x->tls_memsz=read64(f); x->tls_filesz=read64(f); x->tls_module=read64(f);
    }
    nb=read64(f);
    if (main_tls[1]>main_tls[2] || main_tls[2]>1024*1024 || main_tls[0]>size ||
        main_tls[1]>size-main_tls[0] || (main_tls[3] & (main_tls[3]-1)) || main_tls[3]>4096)
        fail("invalid eboot TLS metadata");
    for (uint64_t m=0;m<module_count;++m) {
        LinkedModule *x=&modules[m];
        if (x->base>=size || !x->size || x->size>size-x->base || x->init<x->base || x->init-x->base>=x->size ||
            (x->tls_module && (x->tls_address>=size || x->tls_memsz>size-x->tls_address || x->tls_memsz>1024*1024 ||
                               x->tls_filesz>x->tls_memsz || x->tls_module<2 || x->tls_module>7)))
            fail("invalid linked module metadata");
    }
    if (nb>import_count) fail("invalid binding count");
    for (uint64_t i=0;i<nb;++i) {
        uint64_t index=read64(f),address=read64(f),kind=read64(f);
        int inside=0;
        for (uint64_t m=0;m<module_count;++m)
            if (address>=modules[m].base && address-modules[m].base<modules[m].size) inside=1;
        if (index>=import_count || !inside || (kind!=1 && kind!=2) || bindings[index]) fail("invalid native binding");
        bindings[index]=address; binding_kinds[index]=kind;
    }
    Segment *segments = calloc(ns, sizeof(*segments));
    Reloc *relocs = calloc(nr ? nr : 1, sizeof(*relocs));
    names = calloc(import_count ? import_count : 1, sizeof(*names));
    if (!segments || !relocs || !names) fail("allocation failed");
    for (uint64_t i = 0; i < ns; ++i) {
        segments[i].address = read64(f);
        segments[i].size = read64(f);
        segments[i].flags = read64(f);
        if (segments[i].address > size || segments[i].size > size - segments[i].address ||
            segments[i].address % page_size || segments[i].flags > 7) fail("bad segment");
    }
    if (fread(names, 128, import_count, f) != import_count) fail("truncated import names");
    for (uint64_t i = 0; i < import_count; ++i)
        if (!memchr(names[i], 0, 128)) fail("unterminated import name");
    for (uint64_t i = 0; i < nr; ++i) {
        relocs[i].target = read64(f);
        relocs[i].kind = read64(f);
        relocs[i].value = read64(f);
        relocs[i].addend = read64(f);
        if (!mapped(segments, ns, relocs[i].target, 8) || relocs[i].kind > 2 ||
            (relocs[i].kind && relocs[i].value >= import_count) ||
            (relocs[i].kind != 2 && relocs[i].addend) || relocs[i].addend >= page_size) fail("bad relocation");
    }
    for (uint64_t m=0;m<module_count;++m)
        if (!mapped(segments,ns,modules[m].init,1) || (modules[m].tls_module && !mapped(segments,ns,modules[m].tls_address,modules[m].tls_memsz)))
            fail("unmapped module metadata");
    if (module_count && !mapped(segments,ns,procparam,64)) fail("unmapped procparam");
    for (uint64_t i=0;i<import_count;++i) {
        if (!bindings[i]) continue;
        if (!mapped(segments,ns,bindings[i],1)) fail("unmapped native export");
        if (binding_kinds[i]==1) {
            int executable=0;
            for (uint64_t s=0;s<ns;++s)
                if ((segments[s].flags&1) && bindings[i]>=segments[s].address &&
                    bindings[i]-segments[s].address<segments[s].size) executable=1;
            if (!executable) fail("native function is not executable");
        }
    }
    const int lzcnt_rewrite = lzcnt_compat_needed(isa_host_features()) || lzcnt_forced();
    const size_t lzcnt_stub_bytes = lzcnt_rewrite ? round_page(lzcnt_compat_stub_bytes()) : 0;
    const int bookshelf_unlock = osl_unlock_bookshelf(settings_file);
    const size_t bookshelf_stub_bytes = bookshelf_unlock ? round_page(OSL_BOOKSHELF_STUB_BYTES) : 0;
    const size_t title_exit_stub_bytes = round_page(OSL_TITLE_EXIT_STUB_BYTES);
    const size_t cheat_stub_bytes = round_page(OSL_CHEAT_STUBS_BYTES + OSL_EXPERIENCE_STUBS_BYTES);
    const size_t cheat_flag_bytes = round_page(OSL_CHEAT_COUNT + 1);
    image = allocate(round_page(size) + lzcnt_stub_bytes + bookshelf_stub_bytes + title_exit_stub_bytes + cheat_stub_bytes + cheat_flag_bytes);
    if (fread(image, 1, size, f) != size || fgetc(f) != EOF) fail("incorrect memory image size");
    fclose(f);
    if (runtime_memory_prepare()) {
#ifdef _WIN32
        MessageBoxW(NULL,L"Odin Sphere Leifthrasir could not reserve or commit guest memory. Freeing virtual memory or disk space for the page file may help. Your saved data has not been opened.",
                    L"Odin Sphere Leifthrasir - memory unavailable",MB_OK|MB_ICONERROR);
#endif
        fail("guest memory unavailable before starting GPU or game threads");
    }
    if (!cpu_only && !oslgpu_available()) puts("GPU: no video core in this build; running CPU-side only");
    else if (!cpu_only) {
        char title[128]="Odin Sphere Leifthrasir", serial[16]="UNKNOWN", sfo[4096];
        uint32_t attributes=0;
        snprintf(sfo,sizeof(sfo),"%s/sce_sys/param.sfo",app0 ? app0 : ".");
        sfo_value(sfo,"TITLE",title,sizeof(title),NULL);
        sfo_value(sfo,"TITLE_ID",serial,sizeof(serial),NULL);
        sfo_value(sfo,"ATTRIBUTE",NULL,0,&attributes);
        uint64_t sdk=0;
        if (procparam) memcpy(&sdk,image+procparam+16,8); /* procparam: size, magic, count, sdk_version */
        OslGpuConfig gpu={title,serial,user_dir,settings_file,(uint32_t)sdk,attributes,1920,1080};
        gpu_enabled=1; /* page tracking starts while the rasterizer registers guest memory */
        if (oslgpu_init(&gpu)) fail("GPU initialization failed");
        printf("GPU: window and %s presenter ready; SDK 0x%08x, %u HLE symbols\n",oslgpu_presenter_name(),(unsigned)sdk,oslgpu_symbol_count());
#ifdef _WIN32
        const HangWatchdogConfig watchdog={oslgpu_native_window(),log_folder,log_path[0] ? log_path : NULL,OSL_VERSION_STRING,
                                           crash_game_build,host_os,start_ms,oslgpu_presented_frames,guest_location};
        hang_watchdog_start(&watchdog);
#endif
    }
    unsigned char *traps = allocate(round_page((import_count + 1) * 32));
    unsigned char *data_traps = allocate((import_count + 1) * page_size);
    protect(data_traps, (import_count + 1) * page_size, 0);
    for (uint64_t i = 0; i < import_count; ++i) {
        unsigned char *t = traps + i * 32;
        /* SysV: mov edi, index; movabs rax, handler; jmp rax. No fake return values. */
        uint32_t index = (uint32_t)i;
        uintptr_t handler = (uintptr_t)unresolved;
        t[0] = 0x48; t[1] = 0x89; t[2] = 0xfe; /* mov rsi,rdi: preserve arg0 */
        t[3] = 0xbf; memcpy(t + 4, &index, 4);
        t[8] = 0x48; t[9] = 0xb8; memcpy(t + 10, &handler, 8);
        t[18] = 0xff; t[19] = 0xe0;
    }
    printf("Boot image: %" PRIu64 " bytes, %" PRIu64 " segments, %" PRIu64 " relocations, %" PRIu64 " imports\n",
           size, ns, nr, import_count);
    for (uint64_t i = 0; i < nr; ++i) {
        uintptr_t value = relocs[i].kind == 2 ? (uintptr_t)(data_traps + page_size * relocs[i].value + relocs[i].addend)
                        : relocs[i].kind == 1 ? (uintptr_t)(traps + 32 * relocs[i].value)
                        : (uintptr_t)image + relocs[i].value;        if (relocs[i].kind) {
            uintptr_t resolved = runtime_resolve(names[relocs[i].value], relocs[i].kind == 2);
            if (resolved) value = resolved + relocs[i].addend;
            else if (native_libc && bindings[relocs[i].value]) {
                uint64_t address=bindings[relocs[i].value];
                if (binding_kinds[relocs[i].value]!=relocs[i].kind || !mapped(segments,ns,address,relocs[i].addend+1)) fail("native export kind/range mismatch");
                value=(uintptr_t)image+address+relocs[i].addend;
            }
        }
        memcpy(image + relocs[i].target, &value, 8);
    }
    if (check_imports) {
        /* Lists every import the game would stop at, without running it (needs the GPU
         * library: without --cpu-only its symbols are registered above). */
        unsigned char *checked=calloc(import_count ? import_count : 1,1);
        if (!checked) fail("allocation failed");
        uint64_t missing=0;
        for (uint64_t i=0;i<nr;++i) {
            uint64_t index=relocs[i].value;
            if (!relocs[i].kind || checked[index]) continue;
            checked[index]=1;
            if (runtime_resolve(names[index],relocs[i].kind==2) || (native_libc && bindings[index])) continue;
            printf("MISSING: %s (%s)\n",names[index],runtime_import_name(names[index]));
            ++missing;
        }
        printf("Imports: %" PRIu64 " missing\n",missing);
        runtime_log_flush();
        _exit(missing ? 1 : 0); /* no destructors: GPU threads are running */
    }
    if (render_resolution!=&osl_resolutions[0] || aspect_ratio!=&osl_aspect_ratios[0]) {
        char error[320];
        if (!known_build) fail_running("render resolution and aspect ratio need a supported game build");
        if (game_build.resolution_site_count==0)
            fail_running("render resolution and aspect ratio are not available for this game build");
        if (game_build.snapshot_scale_site &&
            !osl_apply_snapshot_scale(image,size,game_build.snapshot_scale_site,&render_target,error,sizeof(error))) {
            char message[400];
            snprintf(message,sizeof(message),"%s, game build %s",error,game_build.label);
            fail_running(message);
        }
        if (!osl_apply_resolution(image,size,game_build.resolution_sites,game_build.resolution_site_count,
                                  &render_target,error,sizeof(error))) {
            char message[400];
            snprintf(message,sizeof(message),"%s, game build %s",error,game_build.label);
            fail_running(message);
        }
    }
    printf("OSL: render resolution %dx%d (%s)\n",render_target.width,render_target.height,render_resolution->key);
    printf("OSL: Aspect ratio: %s, render target %dx%d\n",aspect_ratio->name,render_target.width,render_target.height);
    if (osl_skip_intro(settings_file)) apply_skip_intro(known_build ? &game_build : NULL,segments,ns,size);
    if (bookshelf_unlock)
        apply_unlock_bookshelf(known_build ? &game_build : NULL,image+round_page(size)+lzcnt_stub_bytes,bookshelf_stub_bytes,size);
    apply_title_menu_exit(app0,paths.image_dir,image+round_page(size)+lzcnt_stub_bytes+bookshelf_stub_bytes,
                          round_page(size)+lzcnt_stub_bytes+bookshelf_stub_bytes,title_exit_stub_bytes,size);
    install_text_glyphs(image,size);
    install_prompt_word(image,size);
    apply_evade_buttons(known_build,size);
    if (known_build) runtime_shop_start(image,size);
    unsigned char *cheat_stubs=image+round_page(size)+lzcnt_stub_bytes+bookshelf_stub_bytes+title_exit_stub_bytes;
    if (install_cheats(settings_file,known_build,segments,ns,size,cheat_stubs,cheat_stubs+cheat_stub_bytes)) protect(cheat_stubs,cheat_stub_bytes,5);
#ifdef _WIN32
    printf("Guest TCB loads redirected to the TEB TLS slot: %" PRIu64 "\n", patch_tcb_loads(segments, ns));
    /* After every other change to guest code except the LZCNT rewrite, whose ranges the stubs keep clear of. Only GPU
     * page tracking and the MOVBE/BMI1 emulation resume faulting guest code. */
    if (gpu_enabled || isa_emulation_needed(isa_host_features())) {
        uint64_t *triples=calloc(ns*3,sizeof(*triples));
        if (!triples) fail_running("allocation failed");
        for (uint64_t i=0;i<ns;++i) {
            triples[3*i]=segments[i].address; triples[3*i+1]=segments[i].size; triples[3*i+2]=segments[i].flags;
        }
        runtime_redzone_install(image,size,triples,ns);
        free(triples);
    }
#endif
    if (lzcnt_rewrite) {
        const char *rewritten_build="";
        LzcntCompatStatus status;
        if (known_build && game_build.lzcnt_offsets) {
            rewritten_build=game_build.label;
            status=lzcnt_compat_apply(image,size,game_build.lzcnt_offsets,lzcnt_shapes,LZCNT_RANGE_COUNT,
                                      image+round_page(size),lzcnt_stub_bytes);
        } else {
            status=lzcnt_compat_install(image,size,entry,image+round_page(size),lzcnt_stub_bytes,&rewritten_build);
        }
        if (status!=LZCNT_COMPAT_OK) {
            char message[330];
            snprintf(message,sizeof(message),"This game executable cannot be adapted to this processor, which lacks LZCNT: %s.",
                     lzcnt_compat_status_text(status));
#ifdef _WIN32
            MessageBoxA(NULL,message,"Odin Sphere Leifthrasir - unsupported processor",MB_OK|MB_ICONERROR);
#endif
            fail_running(message);
        }
        protect(image + round_page(size), lzcnt_stub_bytes, 5);
        printf("LZCNT: %zu instructions rewritten in %d ranges (%s)%s\n",lzcnt_compat_instructions(),LZCNT_RANGE_COUNT,
               rewritten_build,lzcnt_compat_needed(isa_host_features()) ? "" : ", forced");
    }
    protect(traps, round_page((import_count + 1) * 32), 5);
    protect(image, round_page(size), 0);
    int executable_entry = 0;
    for (uint64_t i = 0; i < ns; ++i) {
        protect(image + segments[i].address, round_page(segments[i].size), (unsigned)segments[i].flags);
        if ((segments[i].flags & 1) && entry >= segments[i].address && entry - segments[i].address < segments[i].size)
            executable_entry = 1;
    }
    if (!executable_entry) fail("entry is not executable");
    printf("Mapped %" PRIu64 " bytes, %" PRIu64 " segments; applied %" PRIu64 " relocations\n", size, ns, nr);
    if (native_libc) {
        for (uint64_t m=0;m<module_count;++m) {
            int init_executable=0;
            for (uint64_t i=0;i<ns;++i)
                if ((segments[i].flags&1) && modules[m].init>=segments[i].address && modules[m].init-segments[i].address<segments[i].size) init_executable=1;
            if (!init_executable) fail("module init is not executable");
            if (modules[m].tls_module)
                runtime_set_module_tls(modules[m].tls_module,image+modules[m].tls_address,modules[m].tls_filesz,modules[m].tls_memsz);
        }
        runtime_set_main_tls(image+main_tls[0],main_tls[1],main_tls[2],main_tls[3]);
        runtime_thread_attach_main();
        runtime_set_procparam(image+procparam);
        /* Dependencies start in link order (libc first), as the PS4 dynamic linker does. */
        for (uint64_t m=0;m<module_count;++m) {
            printf("Starting linked module %" PRIu64 " at image offset 0x%" PRIx64 "; native bindings=%" PRIu64 "\n",m,modules[m].init,nb);
            typedef int (ABI *ModuleInit)(uint64_t,void *,void *);
            int result=((ModuleInit)(image+modules[m].init))(0,NULL,NULL);
            printf("Module %" PRIu64 " initializer returned %d\n",m,result);
            if (result) fail("module initializer failed");
        }
    }
    printf("Entering original x86-64 code at guest offset 0x%" PRIx64 "\n", entry);
    entered_game=1;
    struct { uint64_t argc; const char *argv[2]; } params = {1, {"/app0/eboot.bin", NULL}};
#ifdef _WIN32
    typedef void (ABI *Entry)(void *, void (ABI *)(void));
    ((Entry)(image + entry))(&params, guest_exit);
#else
    /* The guest main thread runs on a stack below 1 TiB like PS4 stacks. */
    enum { MAIN_STACK=8*1024*1024 };
    unsigned char *stack=runtime_low_map(MAIN_STACK,PROT_READ|PROT_WRITE);
    if (!stack) fail("cannot allocate guest main stack");
    enter_on_stack(image+entry,&params,(void *)guest_exit,stack+MAIN_STACK-64);
#endif
    fail("entry unexpectedly returned");
}
