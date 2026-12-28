/*
 * fmhost: load Fortemedia's FMAPO64.dll (Windows x64 APO) on Linux without Wine.
 * A minimal PE loader plus Windows-ABI stubs for the 182 functions the DLL imports.
 * Step 1: map the image, run its CRT/DllMain, create the capture APO through DllGetClassObject.
 *
 * Paths "C:\..." map to $FMHOST_ROOT/... (lowercased). The registry is in memory.
 * Every stub logs with FMLOG=1; unimplemented imports log "UNIMPL" and return 0.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <malloc.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <wctype.h>
#include <asm/prctl.h>

#define WINAPI __attribute__((ms_abi))
typedef uint16_t WCHAR;
typedef uint32_t DWORD;
typedef int32_t BOOL;
typedef void *HANDLE;
typedef int32_t HRESULT;
typedef struct { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; } GUID;

static int g_log;
#define LOG(...) do { if (g_log) { fprintf(stderr, "[fm] " __VA_ARGS__); fputc('\n', stderr); } } while (0)
#define ERR(...) do { fprintf(stderr, "[fm] " __VA_ARGS__); fputc('\n', stderr); } while (0)

static const char *g_root = "."; /* source folder, read into memory at startup */
static uint8_t *g_base;
static size_t g_size;

/* ---------- strings ---------- */
static size_t wlen(const WCHAR *s) { size_t n = 0; if (s) while (s[n]) n++; return n; }
static char *w2u(const WCHAR *s) { /* ASCII only; caller frees */
    size_t n = wlen(s); char *o = malloc(n + 1);
    for (size_t i = 0; i < n; i++) o[i] = s[i] < 128 ? (char)s[i] : '?';
    o[n] = 0; return o;
}
static void u2w(const char *s, WCHAR *o, size_t cap) {
    size_t i = 0; for (; s[i] && i + 1 < cap; i++) o[i] = (unsigned char)s[i]; if (cap) o[i] = 0;
}
static int wicmp(const WCHAR *a, const WCHAR *b) {
    for (;; a++, b++) { int x = towlower(*a), y = towlower(*b); if (x != y || !x) return x - y; }
}
static char *guidstr(const GUID *g) {
    static __thread char b[64];
    snprintf(b, sizeof b, "{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", g->d1, g->d2, g->d3,
             g->d4[0], g->d4[1], g->d4[2], g->d4[3], g->d4[4], g->d4[5], g->d4[6], g->d4[7]);
    return b;
}


/* ---------- in-memory file system ----------
 * At startup every file under the source folder is read into memory once; paths are kept lowercase and
 * relative, e.g. "windows/system32/drivers/samsfpa.dat". After that nothing touches the disk: reads come from
 * RAM, writes (the DLL's own log files) go to private buffers and are dropped. */
typedef struct { char *path; uint8_t *data; size_t size, cap; } VFile;
static VFile *g_vfs; static int g_nvfs; static pthread_mutex_t g_vfs_mu = PTHREAD_MUTEX_INITIALIZER;
static void vfs_add(const char *rel, uint8_t *data, size_t size) {
    g_vfs = realloc(g_vfs, (g_nvfs + 1) * sizeof *g_vfs);
    char *p = strdup(rel); for (char *q = p; *q; q++) *q = tolower((unsigned char)*q);
    g_vfs[g_nvfs++] = (VFile){ p, data, size, size };
}
static void vfs_load(const char *dir, const char *rel) {
    DIR *d = opendir(dir); struct dirent *e; if (!d) { perror(dir); exit(1); }
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char *full, *r; asprintf(&full, "%s/%s", dir, e->d_name); asprintf(&r, "%s%s%s", rel, *rel ? "/" : "", e->d_name);
        struct stat st; stat(full, &st);
        if (S_ISDIR(st.st_mode)) vfs_load(full, r);
        else { FILE *f = fopen(full, "rb"); uint8_t *b = malloc(st.st_size ? st.st_size : 1);
               if (!f || fread(b, 1, st.st_size, f) != (size_t)st.st_size) { perror(full); exit(1); } fclose(f); vfs_add(r, b, st.st_size); }
        free(full); free(r);
    }
    closedir(d);
}
static VFile *vfs_find(const char *rel) { for (int i = 0; i < g_nvfs; i++) if (!strcmp(g_vfs[i].path, rel)) return &g_vfs[i]; return NULL; }
/* "C:\Windows\System32\x.dat" -> "windows/system32/x.dat" */
static char *vpath(const WCHAR *w) {
    char *u = w2u(w), *p = u;
    if (isalpha((unsigned char)p[0]) && p[1] == ':') p += 2;
    while (*p == '\\' || *p == '/') p++;
    char *o = strdup(p); for (char *q = o; *q; q++) *q = *q == '\\' ? '/' : tolower((unsigned char)*q);
    free(u); return o;
}

/* ---------- handles ---------- */
enum { H_FILE = 1, H_EVENT, H_THREAD, H_MAPPING, H_FIND, H_CONSOLE };
typedef struct Handle {
    int type;
    int fd;                                   /* console */
    VFile *vf; size_t fpos; int scratch;      /* file in the VFS */
    pthread_mutex_t mu; pthread_cond_t cv;    /* event, thread */
    int manual, signaled;
    pthread_t th; int done;                   /* thread */
    char *name; void *mem; size_t size;       /* mapping */
    char **list; int count, pos;              /* find */
} Handle;
static Handle *hnew(int type) {
    Handle *h = calloc(1, sizeof *h); h->type = type;
    pthread_mutex_init(&h->mu, NULL); pthread_cond_init(&h->cv, NULL); return h;
}
#define INVALID_HANDLE ((HANDLE)(intptr_t)-1)
static __thread DWORD t_lasterr;

/* ---------- fake TEB / PEB (read by the MSVC CRT through gs:) ---------- */
static uint8_t g_peb[0x1000];
static void setup_teb(void) {
    uint8_t *teb = calloc(1, 0x2000);
    void **tls = calloc(1088, sizeof(void *));
    uintptr_t sp = (uintptr_t)&teb;
    *(void **)(teb + 0x08) = (void *)(sp + 0x10000);        /* StackBase (approximate) */
    *(void **)(teb + 0x10) = (void *)(sp - (8 << 20));      /* StackLimit */
    *(void **)(teb + 0x30) = teb;                           /* NtTib.Self */
    *(uint64_t *)(teb + 0x40) = getpid();
    *(uint64_t *)(teb + 0x48) = syscall(SYS_gettid);
    *(void **)(teb + 0x58) = tls;                           /* ThreadLocalStoragePointer */
    *(void **)(teb + 0x60) = g_peb;
    syscall(SYS_arch_prctl, ARCH_SET_GS, teb);
}

/* ---------- KERNEL32 ---------- */
static WINAPI DWORD k_GetLastError(void) { return t_lasterr; }
static WINAPI void k_SetLastError(DWORD e) { t_lasterr = e; }
static WINAPI HANDLE k_GetProcessHeap(void) { return (HANDLE)0x1000; }
static WINAPI void *k_HeapAlloc(HANDLE h, DWORD fl, size_t n) { (void)h; return fl & 8 ? calloc(1, n ? n : 1) : malloc(n ? n : 1); }
static WINAPI BOOL k_HeapFree(HANDLE h, DWORD fl, void *p) { (void)h; (void)fl; free(p); return 1; }
static WINAPI void *k_HeapReAlloc(HANDLE h, DWORD fl, void *p, size_t n) {
    (void)h; size_t old = p ? malloc_usable_size(p) : 0; void *q = realloc(p, n ? n : 1);
    if (q && (fl & 8) && n > old) memset((char *)q + old, 0, n - old); return q;
}
static WINAPI size_t k_HeapSize(HANDLE h, DWORD fl, const void *p) { (void)h; (void)fl; return malloc_usable_size((void *)p); }
static WINAPI void *k_GlobalAlloc(DWORD fl, size_t n) { return fl & 0x40 ? calloc(1, n) : malloc(n); }
static WINAPI void *k_GlobalFree(void *p) { free(p); return NULL; }
static WINAPI void *k_LocalAlloc(DWORD fl, size_t n) { return fl & 0x40 ? calloc(1, n) : malloc(n); }
static WINAPI void *k_LocalFree(void *p) { free(p); return NULL; }
static WINAPI BOOL k_VirtualLock(void *p, size_t n) { (void)p; (void)n; return 1; }

typedef struct { pthread_mutex_t *m; } CS; /* CRITICAL_SECTION is 40 bytes; we use the first 8 */
static WINAPI void k_InitializeCriticalSection(CS *c) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    c->m = malloc(sizeof *c->m); pthread_mutex_init(c->m, &a);
}
static WINAPI BOOL k_InitializeCriticalSectionEx(CS *c, DWORD spin, DWORD fl) { (void)spin; (void)fl; k_InitializeCriticalSection(c); return 1; }
static WINAPI BOOL k_InitializeCriticalSectionAndSpinCount(CS *c, DWORD spin) { (void)spin; k_InitializeCriticalSection(c); return 1; }
static WINAPI void k_EnterCriticalSection(CS *c) { pthread_mutex_lock(c->m); }
static WINAPI void k_LeaveCriticalSection(CS *c) { pthread_mutex_unlock(c->m); }
static WINAPI void k_DeleteCriticalSection(CS *c) { if (c->m) { pthread_mutex_destroy(c->m); free(c->m); c->m = NULL; } }

#define MAXSLOT 256
static __thread void *t_slots[MAXSLOT];
static int g_nslot;
static WINAPI DWORD k_TlsAlloc(void) { return g_nslot < MAXSLOT ? (DWORD)g_nslot++ : 0xffffffff; }
static WINAPI BOOL k_TlsFree(DWORD i) { (void)i; return 1; }
static WINAPI void *k_TlsGetValue(DWORD i) { t_lasterr = 0; return i < MAXSLOT ? t_slots[i] : NULL; }
static WINAPI BOOL k_TlsSetValue(DWORD i, void *v) { if (i >= MAXSLOT) return 0; t_slots[i] = v; return 1; }
static WINAPI DWORD k_FlsAlloc(void *cb) { (void)cb; return k_TlsAlloc(); }

static WINAPI HANDLE k_CreateEventW(void *sa, BOOL manual, BOOL init, const WCHAR *name) {
    (void)sa; Handle *h = hnew(H_EVENT); h->manual = manual; h->signaled = init;
    if (name) { char *n = w2u(name); LOG("CreateEventW %s", n); free(n); }
    return h;
}
static WINAPI HANDLE k_OpenEventW(DWORD acc, BOOL inh, const WCHAR *name) { (void)acc; (void)inh; char *n = w2u(name); LOG("OpenEventW %s -> NULL", n); free(n); t_lasterr = 2; return NULL; }
static pthread_mutex_t g_any_mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_any_cv = PTHREAD_COND_INITIALIZER;
static void any_signal(void) { pthread_mutex_lock(&g_any_mu); pthread_cond_broadcast(&g_any_cv); pthread_mutex_unlock(&g_any_mu); }
static WINAPI BOOL k_SetEvent(Handle *h) {
    if (!h || h->type != H_EVENT) return 0;
    pthread_mutex_lock(&h->mu); h->signaled = 1; pthread_cond_broadcast(&h->cv); pthread_mutex_unlock(&h->mu); any_signal(); return 1;
}
static WINAPI BOOL k_ResetEvent(Handle *h) { if (!h) return 0; pthread_mutex_lock(&h->mu); h->signaled = 0; pthread_mutex_unlock(&h->mu); return 1; }
static int wait_one(Handle *h, DWORD ms) { /* 0 signaled, 1 timeout */
    if (!h || (intptr_t)h == -1 || (intptr_t)h == -2) return 1;
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000; ts.tv_nsec += (long)(ms % 1000) * 1000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
    pthread_mutex_lock(&h->mu);
    int ok = 1;
    while (!(h->type == H_THREAD ? h->done : h->signaled)) {
        if (ms == 0) { ok = 0; break; }
        if (ms == 0xffffffff) pthread_cond_wait(&h->cv, &h->mu);
        else if (pthread_cond_timedwait(&h->cv, &h->mu, &ts) == ETIMEDOUT) { ok = 0; break; }
    }
    if (ok && h->type == H_EVENT && !h->manual) h->signaled = 0;
    pthread_mutex_unlock(&h->mu);
    return ok ? 0 : 1;
}
static WINAPI DWORD k_WaitForSingleObject(Handle *h, DWORD ms) { return wait_one(h, ms) ? 0x102 : 0; }
static WINAPI DWORD k_WaitForMultipleObjects(DWORD n, Handle **hs, BOOL all, DWORD ms) {
    struct timespec dl; clock_gettime(CLOCK_REALTIME, &dl);
    dl.tv_sec += ms / 1000; dl.tv_nsec += (long)(ms % 1000) * 1000000; if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; }
    pthread_mutex_lock(&g_any_mu);
    for (;;) {
        int cnt = 0;
        for (DWORD i = 0; i < n; i++)
            if (!wait_one(hs[i], 0)) { if (!all) { pthread_mutex_unlock(&g_any_mu); return i; } cnt++; }
        if (all && cnt == (int)n) { pthread_mutex_unlock(&g_any_mu); return 0; }
        if (ms == 0) break;
        if (ms == 0xffffffff) pthread_cond_wait(&g_any_cv, &g_any_mu);
        else if (pthread_cond_timedwait(&g_any_cv, &g_any_mu, &dl) == ETIMEDOUT) break;
    }
    pthread_mutex_unlock(&g_any_mu);
    return 0x102;
}
typedef DWORD (WINAPI *ThreadProc)(void *);
typedef struct { ThreadProc fn; void *arg; Handle *h; } ThreadStart;
static void *thread_tramp(void *p) {
    ThreadStart ts = *(ThreadStart *)p; free(p);
    setup_teb();
    ts.fn(ts.arg);
    pthread_mutex_lock(&ts.h->mu); ts.h->done = 1; pthread_cond_broadcast(&ts.h->cv); pthread_mutex_unlock(&ts.h->mu);
    any_signal();
    return NULL;
}
static WINAPI HANDLE k_CreateThread(void *sa, size_t stk, ThreadProc fn, void *arg, DWORD fl, DWORD *tid) {
    (void)sa; (void)stk; (void)fl;
    Handle *h = hnew(H_THREAD);
    ThreadStart *ts = malloc(sizeof *ts); ts->fn = fn; ts->arg = arg; ts->h = h;
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 8 << 20);
    pthread_create(&h->th, &a, thread_tramp, ts);
    if (tid) *tid = 1000 + (DWORD)(uintptr_t)h % 1000;
    LOG("CreateThread %p", (void *)fn);
    return h;
}
static WINAPI BOOL k_SetThreadPriority(HANDLE h, int p) { (void)h; (void)p; return 1; }
static WINAPI BOOL k_TerminateThread(HANDLE h, DWORD c) { (void)h; (void)c; LOG("TerminateThread"); return 1; }
static WINAPI BOOL k_CloseHandle(HANDLE h) { (void)h; return 1; }
static WINAPI BOOL k_DuplicateHandle(HANDLE sp, HANDLE s, HANDLE dp, HANDLE *d, DWORD a, BOOL i, DWORD o) {
    (void)sp; (void)dp; (void)a; (void)i; (void)o; if (d) *d = s; return 1;
}
static WINAPI void k_Sleep(DWORD ms) { usleep(ms * 1000); }
static WINAPI HANDLE k_GetCurrentProcess(void) { return (HANDLE)(intptr_t)-1; }
static WINAPI HANDLE k_GetCurrentThread(void) { return (HANDLE)(intptr_t)-2; }
static WINAPI DWORD k_GetCurrentProcessId(void) { return (DWORD)getpid(); }
static WINAPI DWORD k_GetCurrentThreadId(void) { return (DWORD)syscall(SYS_gettid); }

static WINAPI BOOL k_QueryPerformanceCounter(int64_t *c) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); *c = t.tv_sec * 10000000LL + t.tv_nsec / 100; return 1;
}
static WINAPI BOOL k_QueryPerformanceFrequency(int64_t *f) { *f = 10000000; return 1; }
static WINAPI void k_GetSystemTimeAsFileTime(uint64_t *ft) {
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t); *ft = t.tv_sec * 10000000ULL + t.tv_nsec / 100 + 116444736000000000ULL;
}
static WINAPI void k_GetLocalTime(uint16_t *st) {
    time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
    st[0] = tm.tm_year + 1900; st[1] = tm.tm_mon + 1; st[2] = tm.tm_wday; st[3] = tm.tm_mday;
    st[4] = tm.tm_hour; st[5] = tm.tm_min; st[6] = tm.tm_sec; st[7] = 0;
}
static WINAPI DWORD k_GetVersion(void) { return (19041u << 16) | 10; }
static WINAPI BOOL k_IsDebuggerPresent(void) { return 0; }
static WINAPI BOOL k_IsProcessorFeaturePresent(DWORD f) { return f == 6 || f == 7 || f == 10 || f == 13 || f == 17; }
static WINAPI void k_OutputDebugStringW(const WCHAR *s) { char *u = w2u(s); LOG("dbg: %s", u); free(u); }
static WINAPI void *k_SetUnhandledExceptionFilter(void *f) { (void)f; return NULL; }
static WINAPI long k_UnhandledExceptionFilter(void *e) { (void)e; ERR("UnhandledExceptionFilter"); return 1; }
static WINAPI BOOL k_TerminateProcess(HANDLE h, unsigned c) { (void)h; ERR("TerminateProcess %u", c); _exit(c); }
static WINAPI void k_ExitProcess(unsigned c) { ERR("ExitProcess %u", c); _exit(c); }
static WINAPI void k_RaiseException(DWORD code, DWORD fl, DWORD n, const uintptr_t *args) {
    (void)fl; ERR("RaiseException %#x (%u args%s)", code, n, code == 0xe06d7363 ? ", C++ throw" : ""); (void)args; abort();
}
static WINAPI void k_RtlCaptureContext(void *c) { memset(c, 0, 1232); }
static WINAPI void *k_RtlLookupFunctionEntry(uint64_t pc, uint64_t *base, void *h) { (void)pc; (void)h; if (base) *base = 0; return NULL; }
static WINAPI void *k_RtlVirtualUnwind(void) { return NULL; }
static WINAPI void k_RtlUnwind(void) { ERR("RtlUnwind"); abort(); }
static WINAPI void *k_RtlPcToFileHeader(void *pc, void **base) {
    *base = ((uint8_t *)pc >= g_base && (uint8_t *)pc < g_base + g_size) ? g_base : NULL; return *base;
}
static WINAPI int k_C_specific_handler(void) { return 1; /* ExceptionContinueSearch */ }
static WINAPI void *k_EncodePointer(void *p) { return p; }
typedef struct { void *head; pthread_mutex_t *m; } SLIST;
static pthread_mutex_t g_slist_mu = PTHREAD_MUTEX_INITIALIZER;
static WINAPI void k_InitializeSListHead(void **h) { h[0] = h[1] = NULL; }
static WINAPI void *k_InterlockedPushEntrySList(void **h, void **e) {
    pthread_mutex_lock(&g_slist_mu); void *old = h[0]; e[0] = old; h[0] = e; pthread_mutex_unlock(&g_slist_mu); return old;
}
static WINAPI void *k_InterlockedFlushSList(void **h) { pthread_mutex_lock(&g_slist_mu); void *o = h[0]; h[0] = NULL; pthread_mutex_unlock(&g_slist_mu); return o; }

/* modules */
#define FAKE_MOD ((HANDLE)0x7ff00000)
static WINAPI HANDLE k_GetModuleHandleW(const WCHAR *n) {
    if (!n) return g_base;
    char *u = w2u(n); LOG("GetModuleHandleW %s", u);
    HANDLE r = strcasestr(u, "fmapo") ? (HANDLE)g_base : FAKE_MOD; free(u); return r;
}
static WINAPI BOOL k_GetModuleHandleExW(DWORD fl, const WCHAR *n, HANDLE *out) { (void)fl; (void)n; *out = g_base; return 1; }
static WINAPI DWORD k_GetModuleFileNameW(HANDLE h, WCHAR *buf, DWORD n) {
    (void)h; u2w("C:\\Windows\\System32\\FMAPO64.dll", buf, n); return (DWORD)wlen(buf);
}
static WINAPI HANDLE k_LoadLibraryExW(const WCHAR *n, HANDLE f, DWORD fl) { (void)f; (void)fl; char *u = w2u(n); LOG("LoadLibraryExW %s", u); free(u); return FAKE_MOD; }
static WINAPI BOOL k_FreeLibrary(HANDLE h) { (void)h; return 1; }
static void *lookup_stub(const char *dll, const char *name);
static WINAPI void *k_GetProcAddress(HANDLE h, const char *name) {
    void *p = (uintptr_t)name < 0x10000 ? NULL : lookup_stub(NULL, name);
    LOG("GetProcAddress %s -> %p", (uintptr_t)name < 0x10000 ? "#ord" : name, p); (void)h;
    return p;
}

/* console / process environment */
static WINAPI HANDLE k_GetStdHandle(DWORD n) { Handle *h = hnew(H_CONSOLE); h->fd = n == (DWORD)-10 ? 0 : n == (DWORD)-11 ? 1 : 2; return h; }
static WINAPI BOOL k_SetStdHandle(DWORD n, HANDLE h) { (void)n; (void)h; return 1; }
static WINAPI DWORD k_GetFileType(Handle *h) { return h && (intptr_t)h != -1 && h->type == H_FILE ? 1 : 2; }
static WINAPI BOOL k_GetConsoleMode(HANDLE h, DWORD *m) { (void)h; (void)m; return 0; }
static WINAPI unsigned k_GetConsoleCP(void) { return 437; }
static WINAPI BOOL k_WriteConsoleW(HANDLE h, const WCHAR *b, DWORD n, DWORD *w, void *r) {
    (void)h; (void)r; if (g_log) for (DWORD i = 0; i < n; i++) fputc(b[i] < 128 ? b[i] : '?', stderr); if (w) *w = n; return 1;
}
static WINAPI BOOL k_ReadConsoleW(void) { return 0; }
static WINAPI BOOL k_SetConsoleCtrlHandler(void *f, BOOL a) { (void)f; (void)a; return 1; }
static WINAPI void k_GetStartupInfoW(uint8_t *si) { memset(si, 0, 104); *(DWORD *)si = 104; }
static char g_cmdA[] = "fmhost.exe";
static WCHAR g_cmdW[] = { 'f', 'm', 'h', 'o', 's', 't', '.', 'e', 'x', 'e', 0 };
static WINAPI char *k_GetCommandLineA(void) { return g_cmdA; }
static WINAPI WCHAR *k_GetCommandLineW(void) { return g_cmdW; }
static WCHAR g_env[4];
static WINAPI WCHAR *k_GetEnvironmentStringsW(void) { return g_env; }
static WINAPI BOOL k_FreeEnvironmentStringsW(WCHAR *p) { (void)p; return 1; }
static WINAPI BOOL k_SetEnvironmentVariableW(const WCHAR *n, const WCHAR *v) { (void)n; (void)v; return 1; }

/* code pages / locale (ASCII is enough here) */
static WINAPI unsigned k_GetACP(void) { return 1252; }
static WINAPI unsigned k_GetOEMCP(void) { return 437; }
static WINAPI BOOL k_IsValidCodePage(unsigned cp) { (void)cp; return 1; }
static WINAPI BOOL k_GetCPInfo(unsigned cp, uint8_t *ci) { (void)cp; memset(ci, 0, 20); *(unsigned *)ci = 1; ci[4] = '?'; return 1; }
static WINAPI int k_MultiByteToWideChar(unsigned cp, DWORD fl, const char *s, int n, WCHAR *d, int dn) {
    (void)cp; (void)fl; if (n < 0) n = (int)strlen(s) + 1;
    if (!dn) return n; int m = n < dn ? n : dn; for (int i = 0; i < m; i++) d[i] = (unsigned char)s[i]; return m;
}
static WINAPI int k_WideCharToMultiByte(unsigned cp, DWORD fl, const WCHAR *s, int n, char *d, int dn, const char *def, BOOL *used) {
    (void)cp; (void)fl; (void)def; if (used) *used = 0; if (n < 0) n = (int)wlen(s) + 1;
    if (!dn) return n; int m = n < dn ? n : dn; for (int i = 0; i < m; i++) d[i] = s[i] < 128 ? (char)s[i] : '?'; return m;
}
static WINAPI int k_CompareStringW(DWORD lcid, DWORD fl, const WCHAR *a, int na, const WCHAR *b, int nb) {
    (void)lcid; if (na < 0) na = (int)wlen(a); if (nb < 0) nb = (int)wlen(b);
    for (int i = 0;; i++) {
        if (i == na || i == nb) return na == nb ? 2 : (i == na ? 1 : 3);
        int x = a[i], y = b[i]; if (fl & 1) { x = towlower(x); y = towlower(y); }
        if (x != y) return x < y ? 1 : 3;
    }
}
static WINAPI int k_LCMapStringW(DWORD lcid, DWORD fl, const WCHAR *s, int n, WCHAR *d, int dn) {
    (void)lcid; if (n < 0) n = (int)wlen(s) + 1; if (!dn) return n;
    for (int i = 0; i < n && i < dn; i++) d[i] = fl & 0x100 ? towlower(s[i]) : fl & 0x200 ? towupper(s[i]) : s[i];
    return n < dn ? n : dn;
}
static WINAPI BOOL k_GetStringTypeW(DWORD t, const WCHAR *s, int n, uint16_t *o) {
    (void)t; if (n < 0) n = (int)wlen(s) + 1;
    for (int i = 0; i < n; i++) {
        int c = s[i]; uint16_t f = 0;
        if (c < 128) {
            if (isupper(c)) f |= 1; if (islower(c)) f |= 2; if (isdigit(c)) f |= 4; if (isspace(c)) f |= 8;
            if (ispunct(c)) f |= 0x10; if (iscntrl(c)) f |= 0x20; if (c == ' ' || c == '\t') f |= 0x40;
            if (isxdigit(c)) f |= 0x80; if (isalpha(c)) f |= 0x100;
        }
        o[i] = f;
    }
    return 1;
}
static WINAPI int k_GetLocaleInfoW(DWORD lcid, DWORD t, WCHAR *d, int n) { (void)lcid; LOG("GetLocaleInfoW %#x", t); if (n) d[0] = 0; return 0; }
static WINAPI DWORD k_GetUserDefaultLCID(void) { return 0x409; }
static WINAPI DWORD k_GetThreadLocale(void) { return 0x409; }
static WINAPI BOOL k_SetThreadLocale(DWORD l) { (void)l; return 1; }
static WINAPI BOOL k_EnumSystemLocalesW(void *f, DWORD fl) { (void)f; (void)fl; return 1; }
static WINAPI BOOL k_IsValidLocale(DWORD l, DWORD f) { (void)l; (void)f; return 1; }
static WINAPI int k_GetDateFormatW(void) { return 0; }
static WINAPI int k_lstrlenW(const WCHAR *s) { return (int)wlen(s); }
static WINAPI int k_lstrcmpW(const WCHAR *a, const WCHAR *b) { while (*a && *a == *b) { a++; b++; } return *a - *b; }
static WINAPI int k_lstrcmpiW(const WCHAR *a, const WCHAR *b) { return wicmp(a, b); }

/* files */
static WINAPI DWORD k_GetSystemDirectoryW(WCHAR *b, unsigned n) { u2w("C:\\Windows\\system32", b, n); return (DWORD)wlen(b); }
static WINAPI HANDLE k_CreateFileW(const WCHAR *name, DWORD acc, DWORD share, void *sa, DWORD disp, DWORD fl, HANDLE tpl) {
    (void)share; (void)sa; (void)fl; (void)tpl;
    char *p = vpath(name);
    pthread_mutex_lock(&g_vfs_mu);
    VFile *vf = vfs_find(p);
    int create = disp == 1 || disp == 2 || disp == 4 || disp == 5;
    Handle *h = NULL;
    if (vf && !(acc & 0x40000000)) { h = hnew(H_FILE); h->vf = vf; }
    else if (create || (acc & 0x40000000)) {   /* writes: a private, discarded buffer */
        h = hnew(H_FILE); h->vf = calloc(1, sizeof(VFile)); h->vf->path = strdup(p); h->scratch = 1;
    }
    pthread_mutex_unlock(&g_vfs_mu);
    LOG("CreateFileW %s (acc %#x disp %u) -> %s", p, acc, disp, !h ? "not found" : h->scratch ? "scratch" : "ok");
    free(p);
    if (!h) { t_lasterr = 2; return INVALID_HANDLE; }
    return h;
}
static WINAPI BOOL k_ReadFile(Handle *h, void *b, DWORD n, DWORD *r, void *ov) {
    (void)ov; if (!h || h->type != H_FILE) return 0;
    size_t left = h->fpos < h->vf->size ? h->vf->size - h->fpos : 0, m = n < left ? n : left;
    memcpy(b, h->vf->data + h->fpos, m); h->fpos += m; if (r) *r = (DWORD)m; return 1;
}
static WINAPI BOOL k_WriteFile(Handle *h, const void *b, DWORD n, DWORD *w, void *ov) {
    (void)ov; if (w) *w = n;
    if (!h || (intptr_t)h == -1) return 0;
    if (h->type == H_CONSOLE) { if (g_log) fwrite(b, 1, n, stderr); return 1; }
    if (h->type == H_FILE && h->scratch) {  /* keep at most 64 KiB of the DLL's own logs, then drop */
        VFile *v = h->vf;
        if (v->size + n <= 65536) {
            if (v->size + n > v->cap) { v->cap = v->size + n + 4096; v->data = realloc(v->data, v->cap); }
            memcpy(v->data + v->size, b, n); v->size += n;
        }
    }
    return 1;
}
static WINAPI DWORD k_GetFileSize(Handle *h, DWORD *hi) {
    if (!h || h->type != H_FILE) return 0xffffffff; if (hi) *hi = (DWORD)((uint64_t)h->vf->size >> 32); return (DWORD)h->vf->size;
}
static WINAPI BOOL k_GetFileSizeEx(Handle *h, int64_t *sz) { if (!h || h->type != H_FILE) return 0; *sz = (int64_t)h->vf->size; return 1; }
static int64_t seek(Handle *h, int64_t off, DWORD m) {
    int64_t base = m == 0 ? 0 : m == 1 ? (int64_t)h->fpos : (int64_t)h->vf->size;
    int64_t np = base + off; if (np < 0) np = 0; h->fpos = (size_t)np; return np;
}
static WINAPI DWORD k_SetFilePointer(Handle *h, int32_t lo, int32_t *hi, DWORD m) {
    if (!h || h->type != H_FILE) return 0xffffffff;
    int64_t r = seek(h, hi ? ((int64_t)*hi << 32) | (uint32_t)lo : lo, m);
    if (hi) *hi = (int32_t)(r >> 32); return (DWORD)r;
}
static WINAPI BOOL k_SetFilePointerEx(Handle *h, int64_t off, int64_t *np, DWORD m) {
    if (!h || h->type != H_FILE) return 0; int64_t r = seek(h, off, m); if (np) *np = r; return 1;
}
static WINAPI BOOL k_FlushFileBuffers(HANDLE h) { (void)h; return 1; }
static WINAPI BOOL k_SetEndOfFile(HANDLE h) { (void)h; return 1; }
static WINAPI BOOL k_DeleteFileW(const WCHAR *n) { (void)n; return 1; }
static WINAPI BOOL k_MoveFileExW(const WCHAR *a, const WCHAR *b, DWORD f) { (void)a; (void)b; (void)f; return 1; }
static void fill_find(Handle *h, uint8_t *fd) {
    memset(fd, 0, 592);
    VFile *v = vfs_find(h->list[h->pos]); const char *base = strrchr(h->list[h->pos], '/') ? strrchr(h->list[h->pos], '/') + 1 : h->list[h->pos];
    *(DWORD *)(fd + 0) = 0x80; *(DWORD *)(fd + 32) = v ? (DWORD)v->size : 0;
    u2w(base, (WCHAR *)(fd + 44), 260);
}
static WINAPI HANDLE k_FindFirstFileW(const WCHAR *pat, uint8_t *fd) {
    char *p = vpath(pat); char *slash = strrchr(p, '/'); const char *glob = slash ? slash + 1 : p;
    size_t dl = slash ? (size_t)(slash - p) : 0;
    Handle *h = hnew(H_FIND);
    for (int i = 0; i < g_nvfs; i++) {
        const char *vp = g_vfs[i].path, *vs = strrchr(vp, '/');
        if ((size_t)(vs ? vs - vp : 0) != dl || strncmp(vp, p, dl)) continue;
        if (fnmatch(glob, vs ? vs + 1 : vp, FNM_CASEFOLD)) continue;
        h->list = realloc(h->list, (h->count + 1) * sizeof(char *)); h->list[h->count++] = strdup(vp);
    }
    LOG("FindFirstFileW %s -> %d match(es)", p, h->count);
    free(p);
    if (!h->count) { t_lasterr = 2; return INVALID_HANDLE; }
    fill_find(h, fd); return h;
}
static WINAPI HANDLE k_FindFirstFileExW(const WCHAR *pat, int lvl, uint8_t *fd, int op, void *f, DWORD fl) { (void)lvl; (void)op; (void)f; (void)fl; return k_FindFirstFileW(pat, fd); }
static WINAPI BOOL k_FindNextFileW(Handle *h, uint8_t *fd) { if (!h || ++h->pos >= h->count) { t_lasterr = 18; return 0; } fill_find(h, fd); return 1; }
static WINAPI BOOL k_FindClose(HANDLE h) { (void)h; return 1; }
static WINAPI BOOL k_PathFileExistsW(const WCHAR *n) { char *p = vpath(n); int ok = vfs_find(p) != NULL; LOG("PathFileExistsW %s -> %d", p, ok); free(p); return ok; }

/* named shared memory (CreateFileMapping with INVALID_HANDLE_VALUE): in-process */
static Handle *g_maps[64]; static int g_nmaps; static pthread_mutex_t g_maps_mu = PTHREAD_MUTEX_INITIALIZER;
static Handle *map_find(const char *n) { for (int i = 0; i < g_nmaps; i++) if (g_maps[i]->name && !strcmp(g_maps[i]->name, n)) return g_maps[i]; return NULL; }
static WINAPI HANDLE k_CreateFileMappingW(HANDLE f, void *sa, DWORD prot, DWORD hi, DWORD lo, const WCHAR *name) {
    (void)f; (void)sa; (void)prot; char *n = name ? w2u(name) : NULL;
    pthread_mutex_lock(&g_maps_mu);
    Handle *h = n ? map_find(n) : NULL;
    if (h) t_lasterr = 183; /* ERROR_ALREADY_EXISTS */
    else { h = hnew(H_MAPPING); h->name = n; h->size = ((size_t)hi << 32) | lo; h->mem = calloc(1, h->size); if (g_nmaps < 64) g_maps[g_nmaps++] = h; t_lasterr = 0; }
    pthread_mutex_unlock(&g_maps_mu);
    LOG("CreateFileMappingW %s size %zu", n ? n : "(anon)", h->size);
    return h;
}
static WINAPI HANDLE k_OpenFileMappingW(DWORD acc, BOOL inh, const WCHAR *name) {
    (void)acc; (void)inh; char *n = w2u(name);
    pthread_mutex_lock(&g_maps_mu); Handle *h = map_find(n); pthread_mutex_unlock(&g_maps_mu);
    LOG("OpenFileMappingW %s -> %s", n, h ? "ok" : "absent"); free(n);
    if (!h) t_lasterr = 2; return h;
}
static WINAPI void *k_MapViewOfFile(Handle *h, DWORD acc, DWORD hi, DWORD lo, size_t n) {
    (void)acc; (void)n; return h && h->type == H_MAPPING ? (char *)h->mem + (((size_t)hi << 32) | lo) : NULL;
}
static WINAPI BOOL k_UnmapViewOfFile(void *p) { (void)p; return 1; }

/* processes / devices / resources: report nothing */
static WINAPI HANDLE k_CreateToolhelp32Snapshot(DWORD f, DWORD p) { (void)f; (void)p; return INVALID_HANDLE; }
static WINAPI BOOL k_false(void) { return 0; }
static WINAPI BOOL k_true(void) { return 1; }
static WINAPI BOOL k_K32EnumProcesses(DWORD *a, DWORD cb, DWORD *need) { (void)a; (void)cb; *need = 0; return 1; }
static WINAPI HANDLE k_null(void) { return NULL; }
static WINAPI BOOL k_DeviceIoControl(HANDLE h, DWORD code, void *in, DWORD ni, void *out, DWORD no, DWORD *ret, void *ov) {
    (void)h; (void)in; (void)ni; (void)out; (void)no; (void)ov; if (ret) *ret = 0; LOG("DeviceIoControl %#x -> fail", code); return 0;
}

/* ---------- USER32 / SHELL32 / SHLWAPI ---------- */
static WINAPI WCHAR *u_CharNextW(WCHAR *p) { return *p ? p + 1 : p; }
static WINAPI int s_StrCmpIW(const WCHAR *a, const WCHAR *b) { return wicmp(a, b); }
static WINAPI HRESULT s_SHGetFolderPathW(void *w, int csidl, HANDLE t, DWORD f, WCHAR *p) { (void)w; (void)t; (void)f; LOG("SHGetFolderPathW %#x", csidl); u2w("C:\\ProgramData", p, 260); return 0; }

/* ---------- ADVAPI32: in-memory registry ---------- */
typedef struct RegVal { char *key, *name; DWORD type; uint8_t *data; DWORD size; struct RegVal *next; } RegVal;
static RegVal *g_reg; static pthread_mutex_t g_reg_mu = PTHREAD_MUTEX_INITIALIZER;
typedef struct { char *path; } RegKey;
static char *keypath(HANDLE parent, const WCHAR *sub) {
    const char *root;
    uintptr_t p = (uintptr_t)parent;
    if ((p >> 32) == 0xffffffff) p &= 0xffffffff; /* predefined keys are sign-extended LONGs */
    if (p == 0x80000000) root = "HKCR"; else if (p == 0x80000001) root = "HKCU"; else if (p == 0x80000002) root = "HKLM";
    else if (p == 0x80000003) root = "HKU"; else root = ((RegKey *)parent)->path;
    char *s = sub ? w2u(sub) : strdup("");
    char *o; asprintf(&o, "%s%s%s", root, *s ? "\\" : "", s); free(s);
    for (char *q = o; *q; q++) *q = tolower((unsigned char)*q);
    return o;
}
static RegVal *reg_get(const char *key, const char *name) {
    for (RegVal *v = g_reg; v; v = v->next) if (!strcmp(v->key, key) && !strcasecmp(v->name, name)) return v; return NULL;
}
static int reg_key_exists(const char *key) {
    size_t n = strlen(key);
    for (RegVal *v = g_reg; v; v = v->next) if (!strncmp(v->key, key, n) && (v->key[n] == 0 || v->key[n] == '\\')) return 1;
    return 0;
}
static void reg_set(const char *key, const char *name, DWORD type, const void *data, DWORD size) {
    pthread_mutex_lock(&g_reg_mu);
    RegVal *v = reg_get(key, name);
    if (!v) { v = calloc(1, sizeof *v); v->key = strdup(key); v->name = strdup(name); v->next = g_reg; g_reg = v; }
    free(v->data); v->data = malloc(size ? size : 1); memcpy(v->data, data, size); v->size = size; v->type = type;
    pthread_mutex_unlock(&g_reg_mu);
}
static WINAPI long a_RegOpenKeyExW(HANDLE h, const WCHAR *sub, DWORD o, DWORD sam, HANDLE *out) {
    (void)o; (void)sam; char *p = keypath(h, sub); int ok = reg_key_exists(p);
    LOG("RegOpenKeyExW %s -> %s", p, ok ? "ok" : "not found");
    if (!ok) { free(p); return 2; }
    RegKey *k = malloc(sizeof *k); k->path = p; *out = k; return 0;
}
static WINAPI long a_RegCreateKeyExW(HANDLE h, const WCHAR *sub, DWORD r, WCHAR *cls, DWORD o, DWORD sam, void *sa, HANDLE *out, DWORD *disp) {
    (void)r; (void)cls; (void)o; (void)sam; (void)sa; char *p = keypath(h, sub);
    LOG("RegCreateKeyExW %s", p);
    RegKey *k = malloc(sizeof *k); k->path = p; *out = k; if (disp) *disp = 2; return 0;
}
static WINAPI long a_RegCloseKey(HANDLE h) { (void)h; return 0; }
static long reg_query(const char *key, const char *name, DWORD *type, uint8_t *data, DWORD *cb) {
    pthread_mutex_lock(&g_reg_mu); RegVal *v = reg_get(key, name); long r = 0;
    if (!v) r = 2;
    else {
        if (type) *type = v->type;
        if (data && cb && *cb < v->size) r = 234;
        else if (data) memcpy(data, v->data, v->size);
        if (cb) *cb = v->size;
    }
    pthread_mutex_unlock(&g_reg_mu);
    LOG("RegQuery %s \\ %s -> %s", key, *name ? name : "(default)", r == 0 ? "ok" : r == 2 ? "not found" : "more data");
    return r;
}
static WINAPI long a_RegQueryValueExW(HANDLE h, const WCHAR *n, DWORD *res, DWORD *type, uint8_t *data, DWORD *cb) {
    (void)res; char *key = keypath(h, NULL), *name = n ? w2u(n) : strdup(""); long r = reg_query(key, name, type, data, cb); free(key); free(name); return r;
}
static WINAPI long a_RegGetValueW(HANDLE h, const WCHAR *sub, const WCHAR *n, DWORD fl, DWORD *type, uint8_t *data, DWORD *cb) {
    (void)fl; char *key = keypath(h, sub), *name = n ? w2u(n) : strdup(""); long r = reg_query(key, name, type, data, cb); free(key); free(name); return r;
}
static WINAPI long a_RegSetValueExW(HANDLE h, const WCHAR *n, DWORD r, DWORD type, const uint8_t *data, DWORD cb) {
    (void)r; char *key = keypath(h, NULL), *name = n ? w2u(n) : strdup("");
    LOG("RegSetValueExW %s \\ %s (type %u, %u bytes)", key, name, type, cb);
    reg_set(key, name, type, data, cb); free(key); free(name); return 0;
}
static WINAPI long a_RegEnumKeyExW(void) { return 259; }
static WINAPI long a_RegQueryInfoKeyW(HANDLE h, WCHAR *c, DWORD *cc, DWORD *r, DWORD *nsub, DWORD *msub, DWORD *mcls, DWORD *nval, DWORD *mvn, DWORD *mvl, DWORD *sd, void *ft) {
    (void)h; (void)c; (void)cc; (void)r; (void)sd; (void)ft;
    if (nsub) *nsub = 0; if (msub) *msub = 0; if (mcls) *mcls = 0; if (nval) *nval = 0; if (mvn) *mvn = 0; if (mvl) *mvl = 0; return 0;
}
static WINAPI long a_zero(void) { return 0; }

/* ---------- OLE32 / OLEAUT32 ---------- */
static WINAPI void *o_CoTaskMemAlloc(size_t n) { return malloc(n ? n : 1); }
static WINAPI void o_CoTaskMemFree(void *p) { free(p); }
static WINAPI void *o_CoTaskMemRealloc(void *p, size_t n) { return realloc(p, n); }
static WINAPI HRESULT o_PropVariantClear(void *pv) { memset(pv, 0, 24); return 0; }
static int parse_guid(const char *s, GUID *g) {
    unsigned a[11];
    if (sscanf(s, "{%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x}", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7], &a[8], &a[9], &a[10]) != 11) return 0;
    g->d1 = a[0]; g->d2 = a[1]; g->d3 = a[2]; for (int i = 0; i < 8; i++) g->d4[i] = a[3 + i]; return 1;
}
static WINAPI HRESULT o_CLSIDFromString(const WCHAR *s, GUID *g) { char *u = w2u(s); int ok = parse_guid(u, g); free(u); return ok ? 0 : 0x800401f3; }
static WINAPI int o_StringFromGUID2(const GUID *g, WCHAR *b, int n) { u2w(guidstr(g), b, n); return n >= 39 ? 39 : 0; }
static void *g_enumerator_obj;
static WINAPI HRESULT o_CoCreateInstance(const GUID *c, void *outer, DWORD ctx, const GUID *iid, void **out) {
    (void)outer; (void)ctx; char cs[64]; strcpy(cs, guidstr(c));
    if (!strcmp(cs, "{bcde0395-e52f-467c-8e3d-c4579291692e}") && g_enumerator_obj) { LOG("CoCreateInstance MMDeviceEnumerator -> fake"); *out = g_enumerator_obj; return 0; }
    LOG("CoCreateInstance %s iid %s -> REGDB_E_CLASSNOTREG", cs, guidstr(iid)); *out = NULL; return (HRESULT)0x80040154;
}
static WINAPI WCHAR *oa_SysAllocString(const WCHAR *s) {
    size_t n = wlen(s); uint32_t *p = malloc(4 + (n + 1) * 2); *p = (uint32_t)(n * 2); memcpy(p + 1, s, (n + 1) * 2); return (WCHAR *)(p + 1);
}
static WINAPI void oa_SysFreeString(WCHAR *s) { if (s) free((uint32_t *)s - 1); }
static WINAPI unsigned oa_SysStringLen(WCHAR *s) { return s ? ((uint32_t *)s)[-1] / 2 : 0; }
static WINAPI HRESULT e_notimpl(void) { return (HRESULT)0x80004001; }

/* ---------- SETUPAPI / cfgmgr: no devices ---------- */
static WINAPI HANDLE sd_GetClassDevsW(const GUID *g, const WCHAR *e, void *w, DWORD f) { (void)e; (void)w; (void)f; LOG("SetupDiGetClassDevsW %s -> none", g ? guidstr(g) : "-"); return INVALID_HANDLE; }
static WINAPI DWORD cm_ListSize(DWORD *len, const GUID *g, const WCHAR *id, DWORD f) { (void)g; (void)id; (void)f; *len = 1; return 0; }
static WINAPI DWORD cm_List(const GUID *g, const WCHAR *id, WCHAR *buf, DWORD len, DWORD f) { (void)g; (void)id; (void)f; if (len) buf[0] = 0; return 0; }

/* ---------- audioeng ---------- */
static WINAPI HRESULT ae_Allocate(uint32_t n, void **p) { return posix_memalign(p, 64, n ? n : 1) ? (HRESULT)0x8007000e : (memset(*p, 0, n), 0); }
static WINAPI void ae_Free(void *p) { free(p); }

/* ---------- stub table ---------- */
typedef struct { const char *name; void *fn; } Stub;
#define S(n, f) { n, (void *)f }
static const Stub stubs[] = {
    S("GetLastError", k_GetLastError), S("SetLastError", k_SetLastError), S("GetProcessHeap", k_GetProcessHeap),
    S("HeapAlloc", k_HeapAlloc), S("HeapFree", k_HeapFree), S("HeapReAlloc", k_HeapReAlloc), S("HeapSize", k_HeapSize),
    S("GlobalAlloc", k_GlobalAlloc), S("GlobalFree", k_GlobalFree), S("LocalAlloc", k_LocalAlloc), S("LocalFree", k_LocalFree),
    S("VirtualLock", k_VirtualLock), S("VirtualUnlock", k_VirtualLock),
    S("InitializeCriticalSection", k_InitializeCriticalSection), S("InitializeCriticalSectionEx", k_InitializeCriticalSectionEx),
    S("InitializeCriticalSectionAndSpinCount", k_InitializeCriticalSectionAndSpinCount),
    S("EnterCriticalSection", k_EnterCriticalSection), S("LeaveCriticalSection", k_LeaveCriticalSection), S("DeleteCriticalSection", k_DeleteCriticalSection),
    S("TlsAlloc", k_TlsAlloc), S("TlsFree", k_TlsFree), S("TlsGetValue", k_TlsGetValue), S("TlsSetValue", k_TlsSetValue),
    S("FlsAlloc", k_FlsAlloc), S("FlsFree", k_TlsFree), S("FlsGetValue", k_TlsGetValue), S("FlsSetValue", k_TlsSetValue),
    S("CreateEventW", k_CreateEventW), S("OpenEventW", k_OpenEventW), S("SetEvent", k_SetEvent), S("ResetEvent", k_ResetEvent),
    S("WaitForSingleObject", k_WaitForSingleObject), S("WaitForMultipleObjects", k_WaitForMultipleObjects),
    S("CreateThread", k_CreateThread), S("SetThreadPriority", k_SetThreadPriority), S("TerminateThread", k_TerminateThread),
    S("CloseHandle", k_CloseHandle), S("DuplicateHandle", k_DuplicateHandle), S("Sleep", k_Sleep),
    S("GetCurrentProcess", k_GetCurrentProcess), S("GetCurrentThread", k_GetCurrentThread),
    S("GetCurrentProcessId", k_GetCurrentProcessId), S("GetCurrentThreadId", k_GetCurrentThreadId),
    S("QueryPerformanceCounter", k_QueryPerformanceCounter), S("QueryPerformanceFrequency", k_QueryPerformanceFrequency),
    S("GetSystemTimeAsFileTime", k_GetSystemTimeAsFileTime), S("GetSystemTimePreciseAsFileTime", k_GetSystemTimeAsFileTime),
    S("GetLocalTime", k_GetLocalTime), S("GetVersion", k_GetVersion),
    S("IsDebuggerPresent", k_IsDebuggerPresent), S("IsProcessorFeaturePresent", k_IsProcessorFeaturePresent),
    S("OutputDebugStringW", k_OutputDebugStringW), S("SetUnhandledExceptionFilter", k_SetUnhandledExceptionFilter),
    S("UnhandledExceptionFilter", k_UnhandledExceptionFilter), S("TerminateProcess", k_TerminateProcess), S("ExitProcess", k_ExitProcess),
    S("RaiseException", k_RaiseException), S("RtlCaptureContext", k_RtlCaptureContext), S("RtlLookupFunctionEntry", k_RtlLookupFunctionEntry),
    S("RtlVirtualUnwind", k_RtlVirtualUnwind), S("RtlUnwind", k_RtlUnwind), S("RtlUnwindEx", k_RtlUnwind), S("RtlPcToFileHeader", k_RtlPcToFileHeader),
    S("__C_specific_handler", k_C_specific_handler), S("EncodePointer", k_EncodePointer), S("DecodePointer", k_EncodePointer),
    S("InitializeSListHead", k_InitializeSListHead), S("InterlockedPushEntrySList", k_InterlockedPushEntrySList), S("InterlockedFlushSList", k_InterlockedFlushSList),
    S("GetModuleHandleW", k_GetModuleHandleW), S("GetModuleHandleExW", k_GetModuleHandleExW), S("GetModuleFileNameW", k_GetModuleFileNameW),
    S("LoadLibraryExW", k_LoadLibraryExW), S("FreeLibrary", k_FreeLibrary), S("GetProcAddress", k_GetProcAddress),
    S("GetStdHandle", k_GetStdHandle), S("SetStdHandle", k_SetStdHandle), S("GetFileType", k_GetFileType),
    S("GetConsoleMode", k_GetConsoleMode), S("GetConsoleCP", k_GetConsoleCP), S("WriteConsoleW", k_WriteConsoleW), S("ReadConsoleW", k_ReadConsoleW),
    S("SetConsoleCtrlHandler", k_SetConsoleCtrlHandler), S("GetStartupInfoW", k_GetStartupInfoW),
    S("GetCommandLineA", k_GetCommandLineA), S("GetCommandLineW", k_GetCommandLineW),
    S("GetEnvironmentStringsW", k_GetEnvironmentStringsW), S("FreeEnvironmentStringsW", k_FreeEnvironmentStringsW), S("SetEnvironmentVariableW", k_SetEnvironmentVariableW),
    S("GetACP", k_GetACP), S("GetOEMCP", k_GetOEMCP), S("IsValidCodePage", k_IsValidCodePage), S("GetCPInfo", k_GetCPInfo),
    S("MultiByteToWideChar", k_MultiByteToWideChar), S("WideCharToMultiByte", k_WideCharToMultiByte),
    S("CompareStringW", k_CompareStringW), S("LCMapStringW", k_LCMapStringW), S("GetStringTypeW", k_GetStringTypeW),
    S("GetLocaleInfoW", k_GetLocaleInfoW), S("GetUserDefaultLCID", k_GetUserDefaultLCID), S("GetThreadLocale", k_GetThreadLocale),
    S("SetThreadLocale", k_SetThreadLocale), S("EnumSystemLocalesW", k_EnumSystemLocalesW), S("IsValidLocale", k_IsValidLocale),
    S("GetDateFormatW", k_GetDateFormatW), S("GetTimeFormatW", k_GetDateFormatW),
    S("lstrlenW", k_lstrlenW), S("lstrcmpW", k_lstrcmpW), S("lstrcmpiW", k_lstrcmpiW),
    S("GetSystemDirectoryW", k_GetSystemDirectoryW), S("CreateFileW", k_CreateFileW), S("ReadFile", k_ReadFile), S("WriteFile", k_WriteFile),
    S("GetFileSize", k_GetFileSize), S("GetFileSizeEx", k_GetFileSizeEx), S("SetFilePointer", k_SetFilePointer), S("SetFilePointerEx", k_SetFilePointerEx),
    S("FlushFileBuffers", k_FlushFileBuffers), S("SetEndOfFile", k_SetEndOfFile), S("DeleteFileW", k_DeleteFileW), S("MoveFileExW", k_MoveFileExW),
    S("FindFirstFileW", k_FindFirstFileW), S("FindFirstFileExW", k_FindFirstFileExW), S("FindNextFileW", k_FindNextFileW), S("FindClose", k_FindClose),
    S("CreateFileMappingW", k_CreateFileMappingW), S("OpenFileMappingW", k_OpenFileMappingW), S("MapViewOfFile", k_MapViewOfFile), S("UnmapViewOfFile", k_UnmapViewOfFile),
    S("CreateToolhelp32Snapshot", k_CreateToolhelp32Snapshot), S("Process32FirstW", k_false), S("Process32NextW", k_false),
    S("K32EnumProcesses", k_K32EnumProcesses), S("OpenProcess", k_null), S("K32GetProcessImageFileNameW", k_false),
    S("FindResourceW", k_null), S("LoadResource", k_null), S("SizeofResource", k_false), S("GetDevicePowerState", k_false),
    S("DeviceIoControl", k_DeviceIoControl), S("SetNamedPipeHandleState", k_false),
    S("CharNextW", u_CharNextW), S("StrCmpIW", s_StrCmpIW), S("PathFileExistsW", k_PathFileExistsW), S("SHGetFolderPathW", s_SHGetFolderPathW),
    S("RegOpenKeyExW", a_RegOpenKeyExW), S("RegCreateKeyExW", a_RegCreateKeyExW), S("RegCloseKey", a_RegCloseKey),
    S("RegQueryValueExW", a_RegQueryValueExW), S("RegGetValueW", a_RegGetValueW), S("RegSetValueExW", a_RegSetValueExW),
    S("RegEnumKeyExW", a_RegEnumKeyExW), S("RegQueryInfoKeyW", a_RegQueryInfoKeyW),
    S("RegDeleteKeyW", a_zero), S("RegDeleteKeyExW", a_zero), S("RegDeleteValueW", a_zero),
    S("InitializeSecurityDescriptor", k_true), S("SetSecurityDescriptorDacl", k_true),
    S("CoTaskMemAlloc", o_CoTaskMemAlloc), S("CoTaskMemFree", o_CoTaskMemFree), S("CoTaskMemRealloc", o_CoTaskMemRealloc),
    S("PropVariantClear", o_PropVariantClear), S("CLSIDFromString", o_CLSIDFromString), S("StringFromGUID2", o_StringFromGUID2),
    S("CoCreateInstance", o_CoCreateInstance),
    S("#2", oa_SysAllocString), S("#6", oa_SysFreeString), S("#7", oa_SysStringLen),
    S("#161", e_notimpl), S("#163", e_notimpl), S("#186", e_notimpl), S("#277", e_notimpl),
    S("SetupDiGetClassDevsW", sd_GetClassDevsW), S("SetupDiEnumDeviceInterfaces", k_false), S("SetupDiEnumDeviceInfo", k_false),
    S("SetupDiGetDeviceInterfaceDetailW", k_false), S("SetupDiGetDeviceInstanceIdW", k_false), S("SetupDiGetDeviceRegistryPropertyW", k_false),
    S("SetupDiDestroyDeviceInfoList", k_true),
    S("CM_Get_Device_Interface_List_SizeW", cm_ListSize), S("CM_Get_Device_Interface_ListW", cm_List),
    S("AERT_Allocate", ae_Allocate), S("AERT_Free", ae_Free),
};
static void *lookup_stub(const char *dll, const char *name) {
    (void)dll; for (size_t i = 0; i < sizeof stubs / sizeof *stubs; i++) if (!strcmp(stubs[i].name, name)) return stubs[i].fn; return NULL;
}

/* Unknown imports: a thunk "mov ecx, idx; movabs rax, unknown; jmp rax". */
static char *g_unknown_names[512]; static int g_nunknown;
static WINAPI uint64_t unknown_import(DWORD idx) { ERR("UNIMPL %s called", g_unknown_names[idx]); return 0; }
static WINAPI uint64_t unknown_method(DWORD idx) { ERR("COM call %s -> E_NOTIMPL", g_unknown_names[idx]); return 0x80004001; }
static void *make_thunk2(const char *name, void *target);
static void *make_thunk(const char *name) { return make_thunk2(name, (void *)unknown_import); }
static void *make_thunk2(const char *name, void *target) {
    static uint8_t *page; static size_t used = 4096;
    if (used + 32 > 4096) { page = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); used = 0; }
    int idx = g_nunknown++; g_unknown_names[idx] = strdup(name);
    uint8_t *t = page + used; used += 32;
    t[0] = 0xb9; memcpy(t + 1, &idx, 4);
    t[5] = 0x48; t[6] = 0xb8; uint64_t f = (uint64_t)target; memcpy(t + 7, &f, 8);
    t[15] = 0xff; t[16] = 0xe0;
    return t;
}

/* ---------- PE loader ---------- */
static uint8_t *load_pe(const char *path) {
    VFile *vf = vfs_find(path); if (!vf) { ERR("%s not in the source folder", path); exit(1); }
    uint8_t *file = vf->data;
    uint32_t pe = *(uint32_t *)(file + 0x3c);
    uint16_t nsec = *(uint16_t *)(file + pe + 6), optsz = *(uint16_t *)(file + pe + 20);
    uint8_t *opt = file + pe + 24;
    uint64_t pref = *(uint64_t *)(opt + 24); uint32_t imgsz = *(uint32_t *)(opt + 56), hdrsz = *(uint32_t *)(opt + 60);
    uint8_t *base = mmap((void *)pref, imgsz, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (base == MAP_FAILED) base = mmap(NULL, imgsz, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) { perror("mmap"); exit(1); }
    memcpy(base, file, hdrsz);
    uint8_t *sh = opt + optsz;
    for (int i = 0; i < nsec; i++, sh += 40) {
        uint32_t va = *(uint32_t *)(sh + 12), rsz = *(uint32_t *)(sh + 16), roff = *(uint32_t *)(sh + 20);
        if (rsz) memcpy(base + va, file + roff, rsz);
    }
    uint8_t *dd = opt + 112;
    int64_t delta = (int64_t)((uint64_t)base - pref);
    uint32_t rrva = *(uint32_t *)(dd + 5 * 8), rsz = *(uint32_t *)(dd + 5 * 8 + 4);
    if (delta && rrva) {
        for (uint8_t *b = base + rrva; b < base + rrva + rsz;) {
            uint32_t page = *(uint32_t *)b, bs = *(uint32_t *)(b + 4);
            if (!bs) break;
            for (uint16_t *e = (uint16_t *)(b + 8); (uint8_t *)e < b + bs; e++)
                if ((*e >> 12) == 10) *(uint64_t *)(base + page + (*e & 0xfff)) += delta;
            b += bs;
        }
    }
    uint32_t irva = *(uint32_t *)(dd + 8);
    int nimp = 0, nmissing = 0;
    for (uint32_t *d = (uint32_t *)(base + irva); d[3]; d += 5) {
        const char *dll = (char *)base + d[3];
        uint64_t *ilt = (uint64_t *)(base + (d[0] ? d[0] : d[4])), *iat = (uint64_t *)(base + d[4]);
        for (; *ilt; ilt++, iat++) {
            char name[128];
            if (*ilt >> 63) snprintf(name, sizeof name, "#%u", (unsigned)(*ilt & 0xffff));
            else snprintf(name, sizeof name, "%s", (char *)base + (*ilt & 0x7fffffff) + 2);
            void *fn = lookup_stub(dll, name);
            if (!fn) { char full[192]; snprintf(full, sizeof full, "%s!%s", dll, name); fn = make_thunk(full); nmissing++; ERR("no stub for %s", full); }
            *iat = (uint64_t)fn; nimp++;
        }
    }
    g_size = imgsz;
    LOG("mapped %s at %p (preferred %#lx), %d imports, %d without stubs", path, base, (unsigned long)pref, nimp, nmissing);
    *(void **)(g_peb + 0x10) = base;          /* PEB.ImageBaseAddress */
    *(void **)(g_peb + 0x30) = (void *)0x1000;/* PEB.ProcessHeap */
    free(vf->data); vf->data = NULL; vf->size = 0; /* the mapped image is all we need */
    return base;
}
static void *pe_export(uint8_t *base, const char *name) {
    uint32_t pe = *(uint32_t *)(base + 0x3c); uint8_t *dd = base + pe + 24 + 112;
    uint8_t *ed = base + *(uint32_t *)dd;
    uint32_t n = *(uint32_t *)(ed + 24), *names = (uint32_t *)(base + *(uint32_t *)(ed + 32));
    uint16_t *ords = (uint16_t *)(base + *(uint32_t *)(ed + 36)); uint32_t *funcs = (uint32_t *)(base + *(uint32_t *)(ed + 28));
    for (uint32_t i = 0; i < n; i++) if (!strcmp((char *)base + names[i], name)) return base + funcs[ords[i]];
    return NULL;
}

/* ---------- COM ---------- */
typedef struct IUnknownVtbl { HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **); uint32_t (WINAPI *AddRef)(void *); uint32_t (WINAPI *Release)(void *); } IUnknownVtbl;
typedef struct { HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **); uint32_t (WINAPI *AddRef)(void *); uint32_t (WINAPI *Release)(void *);
                 HRESULT (WINAPI *CreateInstance)(void *, void *, const GUID *, void **); HRESULT (WINAPI *LockServer)(void *, BOOL); } IClassFactoryVtbl;
#define VT(o) (*(void ***)(o))

/* ---------- host-side COM objects the audio engine would supply ---------- */
typedef struct { GUID fmtid; DWORD pid; } PROPERTYKEY;
typedef struct { uint16_t vt, r1, r2, r3; union { uint32_t ulVal; int32_t lVal; uint64_t uhVal; WCHAR *pwsz; GUID *puuid; struct { uint32_t cb; uint8_t *p; } blob; } u; } PROPVARIANT;
enum { VT_EMPTY = 0, VT_I4 = 3, VT_BOOL = 11, VT_UI4 = 19, VT_LPWSTR = 31, VT_BLOB = 65, VT_CLSID = 72 };

#define MAXPROP 64
typedef struct { void **vtbl; int refs; const char *name; int n; PROPERTYKEY key[MAXPROP]; PROPVARIANT val[MAXPROP]; } PropStore;
static WINAPI HRESULT ps_QI(PropStore *o, const GUID *iid, void **out) { *out = o; o->refs++; (void)iid; return 0; }
static WINAPI uint32_t ps_AddRef(PropStore *o) { return ++o->refs; }
static WINAPI uint32_t ps_Release(PropStore *o) { return --o->refs; }
static WINAPI HRESULT ps_GetCount(PropStore *o, DWORD *n) { *n = o->n; return 0; }
static WINAPI HRESULT ps_GetAt(PropStore *o, DWORD i, PROPERTYKEY *k) { if ((int)i >= o->n) return (HRESULT)0x80070057; *k = o->key[i]; return 0; }
static WINAPI HRESULT ps_GetValue(PropStore *o, const PROPERTYKEY *k, PROPVARIANT *v) {
    memset(v, 0, sizeof *v);
    for (int i = 0; i < o->n; i++)
        if (!memcmp(&o->key[i], k, sizeof *k)) { *v = o->val[i]; LOG("%s.GetValue %s,%u -> vt %u", o->name, guidstr(&k->fmtid), k->pid, v->vt); return 0; }
    LOG("%s.GetValue %s,%u -> empty", o->name, guidstr(&k->fmtid), k->pid);
    return 0;
}
static WINAPI HRESULT ps_SetValue(PropStore *o, const PROPERTYKEY *k, const PROPVARIANT *v) { LOG("%s.SetValue %s,%u vt %u", o->name, guidstr(&k->fmtid), k->pid, v->vt); return 0; }
static WINAPI HRESULT ps_Commit(PropStore *o) { (void)o; return 0; }
static void *ps_vtbl[] = { ps_QI, ps_AddRef, ps_Release, ps_GetCount, ps_GetAt, ps_GetValue, ps_SetValue, ps_Commit };
static PropStore *ps_new(const char *name) { PropStore *o = calloc(1, sizeof *o); o->vtbl = ps_vtbl; o->refs = 1; o->name = name; return o; }
static void ps_set_str(PropStore *o, const char *fmtid, DWORD pid, const char *v) {
    parse_guid(fmtid, &o->key[o->n].fmtid); o->key[o->n].pid = pid; o->val[o->n].vt = VT_LPWSTR;
    WCHAR *w = malloc((strlen(v) + 1) * 2); u2w(v, w, strlen(v) + 1); o->val[o->n].u.pwsz = w; o->n++;
}
static void ps_set_u4(PropStore *o, const char *fmtid, DWORD pid, uint32_t v) {
    parse_guid(fmtid, &o->key[o->n].fmtid); o->key[o->n].pid = pid; o->val[o->n].vt = VT_UI4; o->val[o->n].u.ulVal = v; o->n++;
}

typedef struct { uint16_t tag, ch; uint32_t rate, bps; uint16_t align, bits, cb; uint16_t valid; uint32_t mask; GUID sub; } __attribute__((packed)) WFX;
typedef struct { void **vtbl; int refs; WFX f; } MediaType;
static WINAPI HRESULT mt_QI(MediaType *o, const GUID *iid, void **out) { *out = o; o->refs++; (void)iid; return 0; }
static WINAPI uint32_t mt_AddRef(MediaType *o) { return ++o->refs; }
static WINAPI uint32_t mt_Release(MediaType *o) { return --o->refs; }
static WINAPI HRESULT mt_IsCompressed(MediaType *o, BOOL *c) { (void)o; *c = 0; return 0; }
static WINAPI HRESULT mt_IsEqual(MediaType *o, MediaType *x, DWORD *fl) {
    *fl = 0; if (!x) return 1;
    const WFX *a = &o->f, *b = (const WFX *)((void *(WINAPI *)(void *))VT(x)[5])(x);
    if (a->ch == b->ch && a->rate == b->rate && a->bits == b->bits) *fl = 7;
    return 0;
}
static WINAPI const WFX *mt_GetFormat(MediaType *o) { return &o->f; }
static WINAPI HRESULT mt_GetUncompressed(MediaType *o, uint8_t *u) {
    memcpy(u, &o->f.sub, 16); *(uint32_t *)(u + 16) = o->f.ch; *(uint32_t *)(u + 20) = o->f.bits / 8;
    *(uint32_t *)(u + 24) = o->f.bits; *(float *)(u + 28) = (float)o->f.rate; *(uint32_t *)(u + 32) = o->f.mask; return 0;
}
static void *mt_vtbl[] = { mt_QI, mt_AddRef, mt_Release, mt_IsCompressed, mt_IsEqual, mt_GetFormat, mt_GetUncompressed };
static MediaType *mt_new(int ch, int rate, uint32_t mask) {
    MediaType *o = calloc(1, sizeof *o); o->vtbl = mt_vtbl; o->refs = 1;
    o->f.tag = 0xfffe; o->f.ch = ch; o->f.rate = rate; o->f.bits = 32; o->f.align = ch * 4; o->f.bps = rate * ch * 4;
    o->f.cb = 22; o->f.valid = 32; o->f.mask = mask; parse_guid("{00000003-0000-0010-8000-00aa00389b71}", &o->f.sub);
    return o;
}
static void print_fmt(const char *what, MediaType *m) {
    if (!m) { LOG("%s: (none)", what); return; }
    const WFX *f = (const WFX *)((void *(WINAPI *)(void *))VT(m)[5])(m);
    LOG("%s: tag %#x ch %u rate %u bits %u mask %#x", what, f->tag, f->ch, f->rate, f->bits, f->tag == 0xfffe ? f->mask : 0);
}

typedef struct { uint32_t cbSize; GUID clsid; uint32_t pad;
                 void *endpoint_props, *fx_props, *reserved, *devices;
                 uint32_t sw_dev_index, sw_conn_index; GUID mode; BOOL discovery; uint32_t pad2; } APOInitSystemEffects2;
typedef struct { uint32_t type, pad; void *buf; uint32_t maxframes, pad2; void *fmt; uint32_t sig, pad3; } APO_CONNECTION_DESCRIPTOR;
typedef struct { void *buf; uint32_t valid, flags, sig, pad; } APO_CONNECTION_PROPERTY;
#define VTCALL(o, i, T) ((T)VT(o)[i])
/* A COM object whose methods (beyond IUnknown) only log their slot and return E_NOTIMPL. */
typedef struct { void **vtbl; int refs; const char *name; } LogObj;
static WINAPI HRESULT lo_QI(LogObj *o, const GUID *iid, void **out) { LOG("%s.QueryInterface %s -> self", o->name, guidstr(iid)); *out = o; o->refs++; return 0; }
static WINAPI uint32_t lo_AddRef(LogObj *o) { return ++o->refs; }
static WINAPI uint32_t lo_Release(LogObj *o) { return --o->refs; }
static LogObj *logobj_new(const char *name, void **override, int noverride) {
    LogObj *o = calloc(1, sizeof *o); o->name = name; o->refs = 1;
    o->vtbl = calloc(40, sizeof(void *)); o->vtbl[0] = lo_QI; o->vtbl[1] = lo_AddRef; o->vtbl[2] = lo_Release;
    for (int i = 3; i < 40; i++) {
        if (i < noverride && override[i]) { o->vtbl[i] = override[i]; continue; }
        char n[96]; snprintf(n, sizeof n, "%s slot %d", name, i); o->vtbl[i] = make_thunk2(n, (void *)unknown_method);
    }
    return o;
}
static WINAPI HRESULT dc_GetCount(LogObj *o, uint32_t *n) { LOG("%s.GetCount -> 1", o->name); *n = 1; return 0; }
static LogObj *g_device;
static WINAPI HRESULT dc_Item(LogObj *o, uint32_t i, void **dev) { LOG("%s.Item(%u)", o->name, i); *dev = g_device; g_device->refs++; return 0; }
static void *g_endpoint_props;
static LogObj *g_devcoll;

/* ---- speaker reference: fake WASAPI loopback (IAudioClient + IAudioCaptureClient + IAudioRenderClient) ----
 * FMAPO opens the default render endpoint in loopback mode for its echo canceller's reference. The host fills a
 * ring with what the speakers play (2 ch float at REF_RATE); capture packets are 10 ms. */
#define REF_RATE 48000
#define REF_CH 2
#define REF_PKT (REF_RATE / 100)
#define RING (REF_RATE * 2)          /* 2 s */
static float g_ring[RING * REF_CH]; static size_t g_rd, g_wr; static pthread_mutex_t g_ring_mu = PTHREAD_MUTEX_INITIALIZER;
static Handle *g_ref_event; static float g_pkt[REF_PKT * REF_CH]; static uint64_t g_ref_pos;
static int g_ref_started;
void fm_push_ref(const float *frames, size_t n) {   /* interleaved 2 ch */
    pthread_mutex_lock(&g_ring_mu);
    for (size_t i = 0; i < n; i++) {
        g_ring[(g_wr % RING) * 2] = frames[2 * i]; g_ring[(g_wr % RING) * 2 + 1] = frames[2 * i + 1]; g_wr++;
        if (g_wr - g_rd > RING) g_rd = g_wr - RING;
    }
    size_t avail = g_wr - g_rd;
    pthread_mutex_unlock(&g_ring_mu);
    if (g_ref_event && avail >= REF_PKT) k_SetEvent(g_ref_event);
}
static WFX *ref_format(void) {
    WFX *f = malloc(sizeof *f); memset(f, 0, sizeof *f);
    f->tag = 0xfffe; f->ch = REF_CH; f->rate = REF_RATE; f->bits = 32; f->align = REF_CH * 4; f->bps = REF_RATE * REF_CH * 4;
    f->cb = 22; f->valid = 32; f->mask = 3; parse_guid("{00000003-0000-0010-8000-00aa00389b71}", &f->sub); return f;
}
static WINAPI HRESULT ac_Initialize(LogObj *o, int mode, DWORD fl, int64_t dur, int64_t per, const WFX *fmt, const GUID *sess) {
    LOG("%s.Initialize(mode %d, flags %#x, buffer %lld, period %lld, %u ch %u Hz %u bit)", o->name, mode, fl, (long long)dur, (long long)per, fmt->ch, fmt->rate, fmt->bits);
    (void)sess; return 0;
}
static WINAPI HRESULT ac_GetBufferSize(LogObj *o, uint32_t *n) { (void)o; *n = RING; return 0; }
static WINAPI HRESULT ac_GetStreamLatency(LogObj *o, int64_t *l) { (void)o; *l = 100000; return 0; }
static WINAPI HRESULT ac_GetCurrentPadding(LogObj *o, uint32_t *n) { (void)o; *n = 0; return 0; }
static WINAPI HRESULT ac_IsFormatSupported(LogObj *o, int mode, const WFX *f, WFX **closest) { (void)o; (void)mode; if (closest) *closest = NULL; return f->rate == REF_RATE && f->ch == REF_CH ? 0 : 1; }
static WINAPI HRESULT ac_GetMixFormat(LogObj *o, WFX **f) { LOG("%s.GetMixFormat", o->name); *f = ref_format(); return 0; }
static WINAPI HRESULT ac_GetDevicePeriod(LogObj *o, int64_t *def, int64_t *min) { (void)o; if (def) *def = 100000; if (min) *min = 30000; return 0; }
static WINAPI HRESULT ac_Start(LogObj *o) { LOG("%s.Start", o->name); g_ref_started = 1; return 0; }
static WINAPI HRESULT ac_Stop(LogObj *o) { LOG("%s.Stop", o->name); g_ref_started = 0; return 0; }
static WINAPI HRESULT ac_Reset(LogObj *o) { (void)o; pthread_mutex_lock(&g_ring_mu); g_rd = g_wr; pthread_mutex_unlock(&g_ring_mu); return 0; }
static WINAPI HRESULT ac_SetEventHandle(LogObj *o, Handle *h) { LOG("%s.SetEventHandle", o->name); g_ref_event = h; return 0; }
static LogObj *g_capclient, *g_renclient;
static WINAPI HRESULT ac_GetService(LogObj *o, const GUID *iid, void **out) {
    const char *g = guidstr(iid);
    if (!strcmp(g, "{c8adbd64-e71e-48a0-a4de-185c395cd317}")) { LOG("%s.GetService(IAudioCaptureClient)", o->name); *out = g_capclient; return 0; }
    if (!strcmp(g, "{f294acfc-3146-4483-a7bf-addca7c260e2}")) { LOG("%s.GetService(IAudioRenderClient)", o->name); *out = g_renclient; return 0; }
    ERR("%s.GetService %s -> E_NOINTERFACE", o->name, g); *out = NULL; return (HRESULT)0x80004002;
}
static WINAPI HRESULT cc_GetBuffer(LogObj *o, float **data, uint32_t *frames, DWORD *fl, uint64_t *devpos, uint64_t *qpc) {
    (void)o;
    pthread_mutex_lock(&g_ring_mu);
    if (g_wr - g_rd < REF_PKT) { pthread_mutex_unlock(&g_ring_mu); *frames = 0; *data = NULL; return 0x08890001; /* AUDCLNT_S_BUFFER_EMPTY */ }
    for (int i = 0; i < REF_PKT; i++) { g_pkt[2 * i] = g_ring[((g_rd + i) % RING) * 2]; g_pkt[2 * i + 1] = g_ring[((g_rd + i) % RING) * 2 + 1]; }
    pthread_mutex_unlock(&g_ring_mu);
    *data = g_pkt; *frames = REF_PKT; if (fl) *fl = 0; if (devpos) *devpos = g_ref_pos;
    if (qpc) { int64_t c; k_QueryPerformanceCounter(&c); *qpc = (uint64_t)c; }
    return 0;
}
static long g_ref_pkts;
static WINAPI HRESULT cc_ReleaseBuffer(LogObj *o, uint32_t n) { (void)o; pthread_mutex_lock(&g_ring_mu); g_rd += n; g_ref_pos += n; g_ref_pkts++; pthread_mutex_unlock(&g_ring_mu); return 0; }
static WINAPI HRESULT cc_GetNextPacketSize(LogObj *o, uint32_t *n) { (void)o; pthread_mutex_lock(&g_ring_mu); *n = g_wr - g_rd >= REF_PKT ? REF_PKT : 0; pthread_mutex_unlock(&g_ring_mu); return 0; }
static float g_render_scratch[RING * REF_CH];
static WINAPI HRESULT rc_GetBuffer(LogObj *o, uint32_t n, float **data) { (void)o; (void)n; *data = g_render_scratch; return 0; }
static WINAPI HRESULT rc_ReleaseBuffer(LogObj *o, uint32_t n, DWORD fl) { (void)o; (void)n; (void)fl; return 0; }
static LogObj *g_audioclient;
static WINAPI HRESULT de_Enum(LogObj *o, int flow, DWORD mask, void **out) { LOG("%s.EnumAudioEndpoints(flow %d, mask %#x)", o->name, flow, mask); *out = g_devcoll; return 0; }
static WINAPI HRESULT de_Default(LogObj *o, int flow, int role, void **out) { LOG("%s.GetDefaultAudioEndpoint(flow %d, role %d)", o->name, flow, role); *out = g_device; return 0; }
static WINAPI HRESULT de_GetDevice(LogObj *o, const WCHAR *id, void **out) { char *u = w2u(id); LOG("%s.GetDevice(%s)", o->name, u); free(u); *out = g_device; return 0; }
static WINAPI HRESULT de_Register(LogObj *o, void *cb) { LOG("%s.RegisterEndpointNotificationCallback", o->name); (void)cb; return 0; }
static WINAPI HRESULT dv_Activate(LogObj *o, const GUID *iid, DWORD ctx, void *params, void **out) {
    (void)ctx; (void)params;
    if (!strcmp(guidstr(iid), "{1cb9ad4c-dbfa-4c32-b178-c2f568a703b2}") && g_audioclient) { LOG("%s.Activate(IAudioClient) -> fake loopback", o->name); *out = g_audioclient; return 0; }
    LOG("%s.Activate %s -> E_NOINTERFACE", o->name, guidstr(iid)); *out = NULL; return (HRESULT)0x80004002;
}
static WINAPI HRESULT dv_OpenProps(LogObj *o, DWORD acc, void **out) { LOG("%s.OpenPropertyStore", o->name); (void)acc; *out = g_endpoint_props; return 0; }
static const char g_devid[] = "{0.0.1.00000000}.{6a1e3f4b-0000-4000-8000-x1carbon7mic}";
static WINAPI HRESULT dv_GetId(LogObj *o, WCHAR **out) { LOG("%s.GetId", o->name); *out = malloc(sizeof(g_devid) * 2); u2w(g_devid, *out, sizeof g_devid); return 0; }
static WINAPI HRESULT dv_GetState(LogObj *o, DWORD *st) { LOG("%s.GetState -> active", o->name); *st = 1; return 0; }

/* Load the DLL, create and initialise the capture APO, lock it for ich channels at rate Hz in 10 ms blocks.
 * Afterwards fm_block() processes g_ibuf (interleaved float, g_frames x g_ich) into g_obuf (g_frames x g_och). */
static void *g_rt; static float *g_ibuf, *g_obuf; static int g_frames, g_ich, g_och;
static APO_CONNECTION_PROPERTY g_pin, g_pout; static APO_CONNECTION_PROPERTY *g_ppin = &g_pin, *g_ppout = &g_pout;
static int fm_setup(int rate_arg, int ich_arg) {
    int argc = 0; char **argv = NULL;
    g_log = getenv("FMLOG") && atoi(getenv("FMLOG"));
    if (getenv("FMHOST_ROOT")) g_root = getenv("FMHOST_ROOT");
    (void)argc; (void)argv;
    vfs_load(g_root, "");
    setup_teb();
    g_base = load_pe("windows/system32/fmapo64.dll");
    /* In-memory patch: FMAPO takes its echo reference from Realtek's driver ("Use APO for ref", IRtkSpkrRefSignal)
     * unless samsfpa.dat parameter 0x147 clears that bit; Lenovo's file has no 0x147, so the default (APO ref)
     * applies. That path doesn't exist here, so take the WASAPI render-loopback branch instead, which this host
     * serves (fake IAudioClient). At 0x1801f1baa: "je +0x0c" -> "jmp +0x0c". */
    if (g_base == (uint8_t *)0x180000000 && g_base[0x1f1baa] == 0x74 && g_base[0x1f1bab] == 0x0c) {
        g_base[0x1f1baa] = 0xeb; LOG("patched: reference from render loopback");
    } else ERR("reference patch: unexpected bytes, leaving the DLL as is");

    uint32_t pe = *(uint32_t *)(g_base + 0x3c);
    BOOL (WINAPI *entry)(void *, DWORD, void *) = (void *)(g_base + *(uint32_t *)(g_base + pe + 24 + 16));
    LOG("calling DllMain(PROCESS_ATTACH)");
    BOOL ok = entry(g_base, 1, NULL);
    LOG("DllMain returned %d", ok);
    if (!ok) return -1;

    HRESULT (WINAPI *DllGetClassObject)(const GUID *, const GUID *, void **) = pe_export(g_base, "DllGetClassObject");
    GUID clsid, iid_cf, iid_unk, iid_apo;
    parse_guid("{70306ef0-7851-11dc-8314-0800200c9a66}", &clsid);   /* FMAPOMFX = CFMAPOCAP (mic) */
    parse_guid("{00000001-0000-0000-c000-000000000046}", &iid_cf);
    parse_guid("{00000000-0000-0000-c000-000000000046}", &iid_unk);
    parse_guid("{fd7f2b29-24d0-4b5c-b177-592c39f9ca10}", &iid_apo);  /* IAudioProcessingObject */
    void *cf = NULL;
    HRESULT hr = DllGetClassObject(&clsid, &iid_cf, &cf);
    LOG("DllGetClassObject(CFMAPOCAP) hr=%#x factory=%p", (unsigned)hr, cf);
    if (hr) return -1;
    void *unk = NULL;
    hr = ((IClassFactoryVtbl *)VT(cf))->CreateInstance(cf, NULL, &iid_unk, &unk);
    LOG("CreateInstance hr=%#x obj=%p", (unsigned)hr, unk);
    if (hr) return -1;
    void *apo = NULL;
    hr = ((IUnknownVtbl *)VT(unk))->QueryInterface(unk, &iid_apo, &apo);
    LOG("QueryInterface(IAudioProcessingObject) hr=%#x apo=%p", (unsigned)hr, apo);
    if (hr) return -1;

    /* ---- step 2: Initialize, formats, LockForProcess, APOProcess ---- */
    PropStore *ep = ps_new("EndpointProps"), *fx = ps_new("FxProps");
    /* the endpoint's hardware id: FMAPO parses SVID/SSID from it to pick per-model files (samsfpa_%4x*.dat) */
    ps_set_str(ep, "{b3f8fa53-0004-438e-9003-51a46e139bfc}", 2, "INTELAUDIO\\FUNC_01&VEN_10EC&DEV_0285&SUBSYS_17AA2293&REV_1000");
    ps_set_u4(ep, "{1da5d803-d492-4edd-8c23-e0c0ffee7f0e}", 0, 4); /* PKEY_AudioEndpoint_FormFactor = Microphone */
    ps_set_u4(fx, "{2b24be42-a892-11dc-8314-0800200c9a66}", 2, 0x1);       /* from OemXAudioExtFM_TH_17AA2293.inf */
    ps_set_u4(fx, "{2b24be42-a892-11dc-8314-0800200c9a66}", 7, 0x800000);
    APOInitSystemEffects2 init = { 0 };
    void *dv_over[7] = { 0, 0, 0, (void *)dv_Activate, (void *)dv_OpenProps, (void *)dv_GetId, (void *)dv_GetState };
    g_device = logobj_new("IMMDevice", dv_over, 7);
    void *dc_over[5] = { 0, 0, 0, (void *)dc_GetCount, (void *)dc_Item };
    LogObj *devs = logobj_new("IMMDeviceCollection", dc_over, 5);
    g_devcoll = devs; g_endpoint_props = ep;
    void *de_over[7] = { 0, 0, 0, (void *)de_Enum, (void *)de_Default, (void *)de_GetDevice, (void *)de_Register };
    g_enumerator_obj = logobj_new("IMMDeviceEnumerator", de_over, 7);
    void *ac_over[15] = { 0, 0, 0, (void *)ac_Initialize, (void *)ac_GetBufferSize, (void *)ac_GetStreamLatency, (void *)ac_GetCurrentPadding,
                          (void *)ac_IsFormatSupported, (void *)ac_GetMixFormat, (void *)ac_GetDevicePeriod, (void *)ac_Start, (void *)ac_Stop,
                          (void *)ac_Reset, (void *)ac_SetEventHandle, (void *)ac_GetService };
    g_audioclient = logobj_new("IAudioClient", ac_over, 15);
    void *cc_over[6] = { 0, 0, 0, (void *)cc_GetBuffer, (void *)cc_ReleaseBuffer, (void *)cc_GetNextPacketSize };
    g_capclient = logobj_new("IAudioCaptureClient", cc_over, 6);
    void *rc_over[5] = { 0, 0, 0, (void *)rc_GetBuffer, (void *)rc_ReleaseBuffer };
    g_renclient = logobj_new("IAudioRenderClient", rc_over, 5);
    init.cbSize = sizeof init; init.clsid = clsid; init.endpoint_props = ep; init.fx_props = fx; init.devices = devs;
    const char *mode = getenv("FMMODE") ? getenv("FMMODE") : "{c18e2f7e-933d-4965-b7d1-1eef228d2af3}"; /* DEFAULT */
    parse_guid(mode, &init.mode);
    LOG("Initialize at %p (rva %#lx)", VT(apo)[6], (unsigned long)((uint8_t *)VT(apo)[6] - g_base));
    LOG("Initialize(APOInitSystemEffects2, %zu bytes, mode %s)", sizeof init, mode);
    hr = VTCALL(apo, 6, HRESULT (WINAPI *)(void *, uint32_t, void *))(apo, sizeof init, &init);
    LOG("Initialize hr=%#x", (unsigned)hr);
    if (hr) return -1;
    uint32_t inch = 0;
    hr = VTCALL(apo, 9, HRESULT (WINAPI *)(void *, uint32_t *))(apo, &inch);
    LOG("GetInputChannelCount hr=%#x -> %u", (unsigned)hr, inch);
    int rates[] = { 48000, 16000 }, chans[] = { 4, 2, 1 };
    for (int ri = 0; ri < 2; ri++) for (int ci = 0; ci < 3; ci++) {
        MediaType *req = mt_new(chans[ci], rates[ri], chans[ci] == 4 ? 0x33 : chans[ci] == 2 ? 0x3 : 0x4), *sup = NULL;
        hr = VTCALL(apo, 7, HRESULT (WINAPI *)(void *, void *, void *, void **))(apo, NULL, req, (void **)&sup);
        char what[96]; snprintf(what, sizeof what, "IsInputFormatSupported(%dch %d) hr=%#x supported", chans[ci], rates[ri], (unsigned)hr);
        print_fmt(what, sup);
    }

    /* ---- step 3: output format, LockForProcess, APOProcess over a raw float32 file ---- */
    GUID iid_cfg, iid_rt; parse_guid("{0e5ed805-aba6-49c3-8f9a-2b8c889c4fa8}", &iid_cfg); parse_guid("{9e1d6a6d-ddbc-4e95-a4c7-ad64ba37846c}", &iid_rt);
    void *cfg = NULL, *rt = NULL;
    hr = ((IUnknownVtbl *)VT(apo))->QueryInterface(apo, &iid_cfg, &cfg); ERR("QI Configuration hr=%#x", (unsigned)hr); if (hr) return -1;
    hr = ((IUnknownVtbl *)VT(apo))->QueryInterface(apo, &iid_rt, &rt); ERR("QI RT hr=%#x", (unsigned)hr); if (hr) return -1;
    int rate = rate_arg, ich = ich_arg;
    MediaType *in_t = mt_new(ich, rate, ich == 4 ? 0x33 : ich == 2 ? 0x3 : 0x4), *in_sup = NULL;
    hr = VTCALL(apo, 7, HRESULT (WINAPI *)(void *, void *, void *, void **))(apo, NULL, in_t, (void **)&in_sup);
    print_fmt("input format", in_sup);
    MediaType *out_t = NULL;
    for (int oc = 1; oc <= 4; oc *= 2) {
        MediaType *req = mt_new(oc, rate, oc == 4 ? 0x33 : oc == 2 ? 0x3 : 0x4), *sup = NULL;
        hr = VTCALL(apo, 8, HRESULT (WINAPI *)(void *, void *, void *, void **))(apo, in_t, req, (void **)&sup);
        char w[80]; snprintf(w, sizeof w, "IsOutputFormatSupported(%dch) hr=%#x", oc, (unsigned)hr); print_fmt(w, sup);
        int want = getenv("FMOUTCH") ? atoi(getenv("FMOUTCH")) : ich;
        if (!hr && oc == want) out_t = req;
    }
    if (!out_t) { ERR("no output format"); return -1; }
    int och = out_t->f.ch, frames = rate / 100;
    float *ibuf = calloc(frames * ich, 4), *obuf = calloc(frames * och, 4);
    APO_CONNECTION_DESCRIPTOR din = { 0, 0, ibuf, (uint32_t)frames, 0, in_t, 0x41434453, 0 }, dout = { 0, 0, obuf, (uint32_t)frames, 0, out_t, 0x41434453, 0 };
    APO_CONNECTION_DESCRIPTOR *pdin = &din, *pdout = &dout;
    hr = VTCALL(cfg, 3, HRESULT (WINAPI *)(void *, uint32_t, void *, uint32_t, void *))(cfg, 1, &pdin, 1, &pdout);
    LOG("LockForProcess(%dch -> %dch @ %d, %d frames) hr=%#x", ich, och, rate, frames, (unsigned)hr);
    if (hr) return -1;
    g_rt = rt; g_ibuf = ibuf; g_obuf = obuf; g_frames = frames; g_ich = ich; g_och = och;
    g_pin = (APO_CONNECTION_PROPERTY){ ibuf, (uint32_t)frames, 1, 0x41435053, 0 };
    g_pout = (APO_CONNECTION_PROPERTY){ obuf, (uint32_t)frames, 1, 0x41435053, 0 };
    return 0;
}
static void fm_block(void) {
    g_pin.valid = g_frames; g_pin.flags = 1; g_pout.valid = 0;
    VTCALL(g_rt, 3, void (WINAPI *)(void *, uint32_t, void *, uint32_t, void *))(g_rt, 1, &g_ppin, 1, &g_ppout);
}

#ifndef FMHOST_NO_MAIN
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int rate = getenv("FMRATE") ? atoi(getenv("FMRATE")) : 48000, ich = getenv("FMINCH") ? atoi(getenv("FMINCH")) : 4;
    if (fm_setup(rate, ich)) return 1;
    void *rt = g_rt; float *ibuf = g_ibuf, *obuf = g_obuf; int frames = g_frames, och = g_och; HRESULT hr = 0; (void)hr;
    const char *inpath = getenv("FMIN"), *outpath = getenv("FMOUT");
    if (!inpath || !outpath) { ERR("set FMIN/FMOUT to raw float32 files to process"); return 0; }
    FILE *fi = fopen(inpath, "rb"), *fo = fopen(outpath, "wb"); if (!fi || !fo) { perror("FMIN/FMOUT"); return 1; }
    long blocks = 0; struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    FILE *fr = getenv("FMREF") ? fopen(getenv("FMREF"), "rb") : NULL; float refblk[REF_PKT * REF_CH];
    while (fread(ibuf, 4 * ich, frames, fi) == (size_t)frames) {
        if (fr) { size_t g = fread(refblk, 4 * REF_CH, REF_PKT, fr); if (g < REF_PKT) memset(refblk + g * REF_CH, 0, (REF_PKT - g) * REF_CH * 4); fm_push_ref(refblk, REF_PKT); usleep(getenv("FMPACE") ? atoi(getenv("FMPACE")) : 300); }
        fm_block(); (void)rt;
        fwrite(obuf, 4 * och, frames, fo); blocks++;
        if (blocks == 1) LOG("first APOProcess: out valid %u flags %u", g_pout.valid, g_pout.flags);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double secs = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
    ERR("reference packets consumed by FMAPO: %ld", g_ref_pkts);
    LOG("processed %ld blocks (%.1f s of audio) in %.2f s, %.1f%% of real time", blocks, blocks / 100.0, secs, 100 * secs / (blocks / 100.0));
    fclose(fi); fclose(fo);
    return 0;
}
#endif
