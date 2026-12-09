// Linux QA observer for Mesa llvmpipe linked to LLVM 19.1.
// cc -O2 -std=c11 -fPIC -shared llvmpipe_llvm_probe.c -o libllvmprobe.so -ldl -pthread
#define _GNU_SOURCE
#include <dlfcn.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

struct Observation {
    uint64_t begin, end, cpu;
    long tid;
    const char *operation;
    char name[96];
};
enum { limit = 65536 };
static struct Observation records[limit];
static atomic_uint count;
static pthread_once_t init = PTHREAD_ONCE_INIT;
static void *(*get_pointer)(void *, void *);
static void *(*run_passes)(void *, const char *, void *, void *);
static void *(*first_function)(void *);
static const char *(*value_name)(void *);
static const char *output;

static void load_llvm(void) {
    output = getenv("AT1_LLVM_COST_FILE");
    void *lib = dlopen("libLLVM.so.19.1", RTLD_NOLOAD | RTLD_LAZY);
    if (lib) {
        get_pointer = dlsym(lib, "LLVMGetPointerToGlobal");
        run_passes = dlsym(lib, "LLVMRunPasses");
        first_function = dlsym(lib, "LLVMGetFirstFunction");
        value_name = dlsym(lib, "LLVMGetValueName");
    }
    if (!get_pointer || !run_passes || !first_function || !value_name) {
        fputs("llvmpipe LLVM probe requires Mesa linked to libLLVM.so.19.1\n", stderr);
        abort();
    }
}

static uint64_t now(clockid_t clock) {
    struct timespec t;
    if (clock_gettime(clock, &t)) abort();
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static struct Observation *begin(const char *operation, void *value) {
    if (!output) return NULL;
    unsigned index = atomic_fetch_add_explicit(&count, 1, memory_order_relaxed);
    if (index >= limit) return NULL;
    struct Observation *r = &records[index];
    r->tid = syscall(SYS_gettid);
    r->operation = operation;
    // Passes may invalidate an IR value or its name. Copy before entering LLVM.
    const char *name = value ? value_name(value) : NULL;
    if (name) snprintf(r->name, sizeof(r->name), "%s", name);
    r->cpu = now(CLOCK_THREAD_CPUTIME_ID);
    r->begin = now(CLOCK_MONOTONIC);
    return r;
}

static void end(struct Observation *r) {
    if (!r) return;
    r->end = now(CLOCK_MONOTONIC);
    r->cpu = now(CLOCK_THREAD_CPUTIME_ID) - r->cpu;
}

void *LLVMGetPointerToGlobal(void *engine, void *value) {
    pthread_once(&init, load_llvm);
    struct Observation *r = begin("get_pointer", value);
    void *result = get_pointer(engine, value);
    end(r);
    return result;
}

void *LLVMRunPasses(void *module, const char *passes, void *machine, void *options) {
    pthread_once(&init, load_llvm);
    struct Observation *r = begin("run_passes", first_function(module));
    void *result = run_passes(module, passes, machine, options);
    end(r);
    return result;
}

__attribute__((destructor)) static void report(void) {
    if (!output) return;
    FILE *f = fopen(output, "w");
    if (!f) { perror(output); return; }
    unsigned size = atomic_load_explicit(&count, memory_order_relaxed);
    fprintf(f, "count=%u limit=%u\nbegin_ns\tend_ns\tcpu_ns\ttid\toperation\tvalue\n", size, limit);
    for (unsigned i = 0; i < size && i < limit; ++i) {
        const struct Observation *r = &records[i];
        fprintf(f, "%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%ld\t%s\t%s\n",
                r->begin, r->end, r->cpu, r->tid, r->operation, r->name);
    }
    fclose(f);
}

// The windowed PLAYER drains the device and explicitly calls _Exit.
_Noreturn void _Exit(int status) {
    if (status == 0) report();
    void (*next_exit)(int) = dlsym(RTLD_NEXT, "_Exit");
    if (next_exit) next_exit(status);
    _exit(status);
}
