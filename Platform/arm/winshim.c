/* winshim.c -- Win32 / XDK calls Platform/xbox makes, on POSIX threads and
 * files, for the ARM console build. See xtl.h. */
#define _GNU_SOURCE
#include <strings.h>
#include "xtl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/syscall.h>

/* ----------------------------------------------------------------- paths */

/* "D:\data\x" -> "data/x", "U:\" -> "save/", slashes forward. The game runs
 * from its own folder, so these are relative to it (SF64_ROOT overrides). */
const char *arm_path(const char *p, char *out, size_t n)
{
    const char *root = getenv("SF64_ROOT");
    const char *rest = p;
    const char *pre = "";
    size_t i, k = 0;

    if (p == NULL)
        return NULL;
    if (p[0] && p[1] == ':')
    {
        char d = (char)(p[0] & ~0x20);

        rest = p + 2;
        pre = (d == 'U') ? "save" : (d == 'D') ? "" : "";
    }
    if (root && *root && (p[1] == ':'))
        k += (size_t)snprintf(out + k, n - k, "%s/", root);
    if (*pre)
        k += (size_t)snprintf(out + k, n - k, "%s/", pre);
    while (*rest == '\\' || *rest == '/')
        rest++;
    for (i = 0; rest[i] && k + 1 < n; i++)
        out[k++] = (rest[i] == '\\') ? '/' : rest[i];
    out[k] = 0;
    if (k == 0)
        snprintf(out, n, ".");
    return out;
}

/* ------------------------------------------------------- critical sections */

void InitializeCriticalSection(CRITICAL_SECTION *cs)
{
    pthread_mutex_t *m = (pthread_mutex_t *)calloc(1, sizeof(*m));
    pthread_mutexattr_t a;

    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &a);
    cs->impl[0] = m;
}

void DeleteCriticalSection(CRITICAL_SECTION *cs)
{
    if (cs->impl[0])
    {
        pthread_mutex_destroy((pthread_mutex_t *)cs->impl[0]);
        free(cs->impl[0]);
        cs->impl[0] = NULL;
    }
}

void EnterCriticalSection(CRITICAL_SECTION *cs)
{
    pthread_mutex_lock((pthread_mutex_t *)cs->impl[0]);
}

void LeaveCriticalSection(CRITICAL_SECTION *cs)
{
    pthread_mutex_unlock((pthread_mutex_t *)cs->impl[0]);
}

LONG InterlockedCompareExchange(volatile LONG *d, LONG exch, LONG cmp)
{
    __atomic_compare_exchange_n(d, &cmp, exch, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;
}

LONG InterlockedExchange(volatile LONG *d, LONG v)
{
    return __atomic_exchange_n(d, v, __ATOMIC_SEQ_CST);
}

LONG InterlockedIncrement(volatile LONG *d)
{
    return __atomic_add_fetch(d, 1, __ATOMIC_SEQ_CST);
}

/* ------------------------------------------------------------------- time */

void Sleep(DWORD ms)
{
    struct timespec ts;

    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
}

BOOL QueryPerformanceCounter(LARGE_INTEGER *c)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    c->QuadPart = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    return TRUE;
}

BOOL QueryPerformanceFrequency(LARGE_INTEGER *f)
{
    f->QuadPart = 1000000000LL;
    return TRUE;
}

extern void arm_log_write(const char *s);

void OutputDebugStringA(const char *s)
{
    arm_log_write(s);
}

DWORD GetCurrentThreadId(void)
{
    return (DWORD)syscall(SYS_gettid);
}

void GetSystemTimeAsFileTime(FILETIME *ft)
{
    struct timespec ts;
    uint64_t t;

    clock_gettime(CLOCK_REALTIME, &ts);
    t = ((uint64_t)ts.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)ts.tv_nsec / 100;
    ft->dwLowDateTime = (DWORD)t;
    ft->dwHighDateTime = (DWORD)(t >> 32);
}

BOOL FileTimeToLocalFileTime(const FILETIME *in, FILETIME *out)
{
    time_t t;
    struct tm tmv;
    uint64_t v = ((uint64_t)in->dwHighDateTime << 32) | in->dwLowDateTime;

    t = (time_t)(v / 10000000ull - 11644473600ull);
    localtime_r(&t, &tmv);
    v += (uint64_t)tmv.tm_gmtoff * 10000000ull;
    out->dwLowDateTime = (DWORD)v;
    out->dwHighDateTime = (DWORD)(v >> 32);
    return TRUE;
}

BOOL FileTimeToSystemTime(const FILETIME *ft, SYSTEMTIME *st)
{
    uint64_t v = ((uint64_t)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
    time_t t = (time_t)(v / 10000000ull - 11644473600ull);
    struct tm tmv;

    gmtime_r(&t, &tmv);
    st->wYear = (WORD)(tmv.tm_year + 1900);
    st->wMonth = (WORD)(tmv.tm_mon + 1);
    st->wDayOfWeek = (WORD)tmv.tm_wday;
    st->wDay = (WORD)tmv.tm_mday;
    st->wHour = (WORD)tmv.tm_hour;
    st->wMinute = (WORD)tmv.tm_min;
    st->wSecond = (WORD)tmv.tm_sec;
    st->wMilliseconds = 0;
    return TRUE;
}

/* ------------------------------------------------- handles and threads */

enum { H_THREAD = 1, H_EVENT, H_SEM, H_FILE, H_FIND };

typedef struct Handle
{
    int kind;
    /* threads */
    pthread_t th;
    int started, done, detached_ok;
    LPTHREAD_START_ROUTINE fn;
    LPVOID arg;
    DWORD stack;
    int prio;
    /* events and semaphores share the lock */
    pthread_mutex_t m;
    pthread_cond_t c;
    int manual;
    LONG count, max;
    /* files */
    int fd;
    DIR *dir;
    char pattern[MAX_PATH];
} Handle;

static Handle *hnew(int kind)
{
    Handle *h = (Handle *)calloc(1, sizeof(*h));

    if (h == NULL)
        return NULL;
    h->kind = kind;
    h->fd = -1;
    pthread_mutex_init(&h->m, NULL);
    pthread_cond_init(&h->c, NULL);
    return h;
}

static __thread Handle *tCurrent;

static void *thread_main(void *p)
{
    Handle *h = (Handle *)p;
    DWORD r;

    pthread_mutex_lock(&h->m);
    while (!h->started)
        pthread_cond_wait(&h->c, &h->m);
    pthread_mutex_unlock(&h->m);
    tCurrent = h;
    r = h->fn(h->arg);
    (void)r;
    pthread_mutex_lock(&h->m);
    h->done = 1;
    pthread_cond_broadcast(&h->c);
    pthread_mutex_unlock(&h->m);
    return NULL;
}

static void apply_prio(Handle *h)
{
    struct sched_param sp;
    int policy = SCHED_OTHER;

    memset(&sp, 0, sizeof(sp));
    if (h->prio >= THREAD_PRIORITY_HIGHEST)
    {
        /* the audio and timer threads: real time, low number, so a busy
         * renderer cannot starve them; refused quietly if not allowed */
        policy = SCHED_RR;
        sp.sched_priority = (h->prio >= THREAD_PRIORITY_TIME_CRITICAL) ? 20 : 10;
        pthread_setschedparam(h->th, policy, &sp);
    }
}

HANDLE CreateThread(SECURITY_ATTRIBUTES *sa, DWORD stack, LPTHREAD_START_ROUTINE fn,
                    LPVOID arg, DWORD flags, DWORD *id)
{
    Handle *h = hnew(H_THREAD);
    pthread_attr_t a;

    (void)sa;
    if (h == NULL)
        return NULL;
    h->fn = fn;
    h->arg = arg;
    h->stack = stack;
    pthread_attr_init(&a);
    if (stack < 256 * 1024)
        stack = 256 * 1024;            /* the Xbox stacks were small; glibc needs room */
    pthread_attr_setstacksize(&a, stack);
    if (pthread_create(&h->th, &a, thread_main, h) != 0)
    {
        free(h);
        return NULL;
    }
    if (id)
        *id = 0;
    if (!(flags & CREATE_SUSPENDED))
        ResumeThread(h);
    return h;
}

DWORD ResumeThread(HANDLE hh)
{
    Handle *h = (Handle *)hh;

    pthread_mutex_lock(&h->m);
    h->started = 1;
    pthread_cond_broadcast(&h->c);
    pthread_mutex_unlock(&h->m);
    return 0;
}

BOOL SetThreadPriority(HANDLE hh, int prio)
{
    Handle *h = (Handle *)hh;

    if (h == NULL || h->kind != H_THREAD)
        return FALSE;
    h->prio = prio;
    apply_prio(h);
    return TRUE;
}

void ExitThread(DWORD code)
{
    Handle *h = tCurrent;

    (void)code;
    if (h)
    {
        pthread_mutex_lock(&h->m);
        h->done = 1;
        pthread_cond_broadcast(&h->c);
        pthread_mutex_unlock(&h->m);
    }
    pthread_exit(NULL);
}

HANDLE CreateEvent(SECURITY_ATTRIBUTES *sa, BOOL manual, BOOL initial, const char *name)
{
    Handle *h = hnew(H_EVENT);

    (void)sa;
    (void)name;
    if (h)
    {
        h->manual = manual;
        h->count = initial ? 1 : 0;
    }
    return h;
}

BOOL SetEvent(HANDLE hh)
{
    Handle *h = (Handle *)hh;

    pthread_mutex_lock(&h->m);
    h->count = 1;
    pthread_cond_broadcast(&h->c);
    pthread_mutex_unlock(&h->m);
    return TRUE;
}

BOOL ResetEvent(HANDLE hh)
{
    Handle *h = (Handle *)hh;

    pthread_mutex_lock(&h->m);
    h->count = 0;
    pthread_mutex_unlock(&h->m);
    return TRUE;
}

HANDLE CreateSemaphore(SECURITY_ATTRIBUTES *sa, LONG initial, LONG max, const char *name)
{
    Handle *h = hnew(H_SEM);

    (void)sa;
    (void)name;
    if (h)
    {
        h->count = initial;
        h->max = max;
    }
    return h;
}

BOOL ReleaseSemaphore(HANDLE hh, LONG n, LONG *prev)
{
    Handle *h = (Handle *)hh;

    pthread_mutex_lock(&h->m);
    if (prev)
        *prev = h->count;
    if (h->count + n > h->max || h->count + n < h->count)
        h->count = h->max;
    else
        h->count += n;
    pthread_cond_broadcast(&h->c);
    pthread_mutex_unlock(&h->m);
    return TRUE;
}

DWORD WaitForSingleObject(HANDLE hh, DWORD ms)
{
    Handle *h = (Handle *)hh;
    struct timespec until;
    DWORD rv = WAIT_OBJECT_0;
    int rc = 0;

    if (h == NULL || h == INVALID_HANDLE_VALUE)
        return WAIT_FAILED;
    if (ms != INFINITE)
    {
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += ms / 1000;
        until.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (until.tv_nsec >= 1000000000L)
        {
            until.tv_sec++;
            until.tv_nsec -= 1000000000L;
        }
    }
    pthread_mutex_lock(&h->m);
    for (;;)
    {
        int ready = (h->kind == H_THREAD) ? h->done : (h->count > 0);

        if (ready)
        {
            if (h->kind == H_SEM || (h->kind == H_EVENT && !h->manual))
                h->count--;
            break;
        }
        if (ms == 0)
        {
            rv = WAIT_TIMEOUT;
            break;
        }
        if (ms == INFINITE)
            rc = pthread_cond_wait(&h->c, &h->m);
        else
            rc = pthread_cond_timedwait(&h->c, &h->m, &until);
        if (rc == ETIMEDOUT)
        {
            int ready2 = (h->kind == H_THREAD) ? h->done : (h->count > 0);

            if (ready2)
            {
                if (h->kind == H_SEM || (h->kind == H_EVENT && !h->manual))
                    h->count--;
            }
            else
                rv = WAIT_TIMEOUT;
            break;
        }
    }
    pthread_mutex_unlock(&h->m);
    return rv;
}

BOOL CloseHandle(HANDLE hh)
{
    Handle *h = (Handle *)hh;

    if (h == NULL || h == INVALID_HANDLE_VALUE)
        return FALSE;
    switch (h->kind)
    {
        case H_THREAD:
            pthread_detach(h->th);          /* the record is leaked: threads here live forever */
            return TRUE;
        case H_FILE:
            if (h->fd >= 0)
                close(h->fd);
            break;
        case H_FIND:
            if (h->dir)
                closedir(h->dir);
            break;
        default:
            break;
    }
    pthread_mutex_destroy(&h->m);
    pthread_cond_destroy(&h->c);
    free(h);
    return TRUE;
}

/* ----------------------------------------------------------------- memory */

LPVOID VirtualAlloc(LPVOID addr, size_t size, DWORD type, DWORD prot)
{
    void *p;

    (void)prot;
    if (type & MEM_RESERVE)
    {
        p = mmap(addr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE |
                 (addr ? MAP_FIXED_NOREPLACE : 0), -1, 0);
        if (p == MAP_FAILED)
            return NULL;
        if ((type & MEM_COMMIT) && mprotect(p, size, PROT_READ | PROT_WRITE) != 0)
            return NULL;
        return p;
    }
    if (type & MEM_COMMIT)
    {
        if (addr == NULL)
        {
            p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            return p == MAP_FAILED ? NULL : p;
        }
        if (mprotect(addr, size, PROT_READ | PROT_WRITE) == 0)
            return addr;
        p = mmap(addr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                 -1, 0);
        return p == MAP_FAILED ? NULL : p;
    }
    return NULL;
}

void GlobalMemoryStatus(MEMORYSTATUS *ms)
{
    struct sysinfo si;

    memset(ms, 0, sizeof(*ms));
    ms->dwLength = sizeof(*ms);
    if (sysinfo(&si) == 0)
    {
        ms->dwTotalPhys = (size_t)si.totalram * si.mem_unit;
        ms->dwAvailPhys = ((size_t)si.freeram + (size_t)si.bufferram) * si.mem_unit;
    }
}

BOOL IsBadReadPtr(const void *p, size_t n)
{
    (void)p;
    (void)n;
    return FALSE;
}

/* ------------------------------------------------------------------ files */

HANDLE CreateFileA(const char *name, DWORD access, DWORD share, SECURITY_ATTRIBUTES *sa,
                   DWORD disp, DWORD flags, HANDLE tmpl)
{
    char path[1024];
    int of = 0, fd;
    Handle *h;

    (void)share; (void)sa; (void)flags; (void)tmpl;
    arm_path(name, path, sizeof(path));
    of = (access & GENERIC_WRITE) ? ((access & GENERIC_READ) ? O_RDWR : O_WRONLY) : O_RDONLY;
    switch (disp)
    {
        case CREATE_NEW: of |= O_CREAT | O_EXCL; break;
        case CREATE_ALWAYS: of |= O_CREAT | O_TRUNC; break;
        case OPEN_ALWAYS: of |= O_CREAT; break;
        default: break;
    }
    fd = open(path, of | O_CLOEXEC, 0644);
    if (fd < 0)
        return INVALID_HANDLE_VALUE;
    h = hnew(H_FILE);
    if (h == NULL)
    {
        close(fd);
        return INVALID_HANDLE_VALUE;
    }
    h->fd = fd;
    return h;
}

BOOL ReadFile(HANDLE hh, void *buf, DWORD n, DWORD *got, void *ov)
{
    Handle *h = (Handle *)hh;
    ssize_t r;

    (void)ov;
    r = read(h->fd, buf, n);
    if (r < 0)
    {
        if (got)
            *got = 0;
        return FALSE;
    }
    if (got)
        *got = (DWORD)r;
    return TRUE;
}

BOOL WriteFile(HANDLE hh, const void *buf, DWORD n, DWORD *put, void *ov)
{
    Handle *h = (Handle *)hh;
    ssize_t r;

    (void)ov;
    r = write(h->fd, buf, n);
    if (r < 0)
    {
        if (put)
            *put = 0;
        return FALSE;
    }
    if (put)
        *put = (DWORD)r;
    return TRUE;
}

DWORD SetFilePointer(HANDLE hh, LONG lo, LONG *hi, DWORD method)
{
    Handle *h = (Handle *)hh;
    off_t r;

    (void)hi;
    r = lseek(h->fd, (off_t)lo, method == FILE_BEGIN ? SEEK_SET : method == FILE_CURRENT ? SEEK_CUR : SEEK_END);
    return r < 0 ? INVALID_SET_FILE_POINTER : (DWORD)r;
}

DWORD GetFileSize(HANDLE hh, DWORD *hi)
{
    Handle *h = (Handle *)hh;
    struct stat st;

    if (hi)
        *hi = 0;
    if (fstat(h->fd, &st) != 0)
        return INVALID_SET_FILE_POINTER;
    return (DWORD)st.st_size;
}

BOOL FlushFileBuffers(HANDLE hh)
{
    Handle *h = (Handle *)hh;

    return fsync(h->fd) == 0;
}

BOOL DeleteFileA(const char *name)
{
    char path[1024];

    arm_path(name, path, sizeof(path));
    return unlink(path) == 0;
}

BOOL CreateDirectoryA(const char *name, SECURITY_ATTRIBUTES *sa)
{
    char path[1024];

    (void)sa;
    arm_path(name, path, sizeof(path));
    return mkdir(path, 0755) == 0;
}

DWORD GetFileAttributesA(const char *name)
{
    char path[1024];
    struct stat st;

    arm_path(name, path, sizeof(path));
    if (stat(path, &st) != 0)
        return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

static BOOL find_fill(Handle *h, WIN32_FIND_DATAA *fd)
{
    struct dirent *de;

    while ((de = readdir(h->dir)) != NULL)
    {
        char full[1536];
        struct stat st;
        uint64_t t;

        memset(fd, 0, sizeof(*fd));
        snprintf(fd->cFileName, sizeof(fd->cFileName), "%s", de->d_name);
        snprintf(full, sizeof(full), "%s/%s", h->pattern, de->d_name);
        if (stat(full, &st) == 0)
        {
            fd->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            fd->nFileSizeLow = (DWORD)st.st_size;
            t = ((uint64_t)st.st_mtime + 11644473600ull) * 10000000ull;
            fd->ftLastWriteTime.dwLowDateTime = (DWORD)t;
            fd->ftLastWriteTime.dwHighDateTime = (DWORD)(t >> 32);
            fd->ftCreationTime = fd->ftLastAccessTime = fd->ftLastWriteTime;
        }
        return TRUE;
    }
    return FALSE;
}

/* only "dir\*" patterns are used */
HANDLE FindFirstFileA(const char *pattern, WIN32_FIND_DATAA *fd)
{
    char path[1024];
    size_t n;
    Handle *h;

    arm_path(pattern, path, sizeof(path));
    n = strlen(path);
    if (n >= 2 && path[n - 1] == '*')
        path[n - 1] = 0;
    n = strlen(path);
    while (n > 1 && path[n - 1] == '/')
        path[--n] = 0;
    h = hnew(H_FIND);
    if (h == NULL)
        return INVALID_HANDLE_VALUE;
    h->dir = opendir(path);
    if (h->dir == NULL)
    {
        free(h);
        return INVALID_HANDLE_VALUE;
    }
    snprintf(h->pattern, sizeof(h->pattern), "%s", path);
    if (!find_fill(h, fd))
    {
        closedir(h->dir);
        free(h);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

BOOL FindNextFileA(HANDLE hh, WIN32_FIND_DATAA *fd)
{
    return find_fill((Handle *)hh, fd);
}

BOOL FindClose(HANDLE hh)
{
    return CloseHandle(hh);
}

BOOL GetDiskFreeSpaceExA(const char *dir, ULARGE_INTEGER *avail, ULARGE_INTEGER *total,
                         ULARGE_INTEGER *freeb)
{
    char path[1024];
    struct statvfs sv;

    arm_path(dir, path, sizeof(path));
    if (statvfs(path, &sv) != 0)
        return FALSE;
    if (avail)
        avail->QuadPart = (uint64_t)sv.f_bavail * sv.f_frsize;
    if (total)
        total->QuadPart = (uint64_t)sv.f_blocks * sv.f_frsize;
    if (freeb)
        freeb->QuadPart = (uint64_t)sv.f_bfree * sv.f_frsize;
    return TRUE;
}

DWORD XCreateSaveGame(const char *root, const wchar_t *name, DWORD disp, DWORD flags,
                      char *path, UINT pathlen)
{
    char host[1024];

    (void)root; (void)name; (void)disp; (void)flags;
    arm_path("U:\\", host, sizeof(host));
    mkdir(host, 0755);
    snprintf(path, pathlen, "U:\\");
    return ERROR_SUCCESS;
}

extern void arm_log_flush_exit(void);

/* arch_exit: the game is leaving; there is no dashboard to go back to */
void XLaunchNewImage(const char *a, void *b)
{
    (void)a;
    (void)b;
    arm_log_flush_exit();
}

/* the game fopens "D:/data/..." (src/sys/sys_main.c) */
FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode)
{
    char host[1024];

    if (path && path[0] && path[1] == ':')
        return __real_fopen(arm_path(path, host, sizeof(host)), mode);
    return __real_fopen(path, mode);
}

/* ------------------------------------------------------------ the rest */

BOOL TryEnterCriticalSection(CRITICAL_SECTION *cs)
{
    return pthread_mutex_trylock((pthread_mutex_t *)cs->impl[0]) == 0;
}

#define TLS_MAX 64
static pthread_key_t sTlsKeys[TLS_MAX];
static int sTlsUsed[TLS_MAX];
static pthread_mutex_t sTlsLock = PTHREAD_MUTEX_INITIALIZER;

DWORD TlsAlloc(void)
{
    DWORD i, r = 0xFFFFFFFFu;

    pthread_mutex_lock(&sTlsLock);
    for (i = 0; i < TLS_MAX; i++)
    {
        if (!sTlsUsed[i] && pthread_key_create(&sTlsKeys[i], NULL) == 0)
        {
            sTlsUsed[i] = 1;
            r = i;
            break;
        }
    }
    pthread_mutex_unlock(&sTlsLock);
    return r;
}

BOOL TlsSetValue(DWORD i, LPVOID v)
{
    return i < TLS_MAX && sTlsUsed[i] && pthread_setspecific(sTlsKeys[i], v) == 0;
}

LPVOID TlsGetValue(DWORD i)
{
    return (i < TLS_MAX && sTlsUsed[i]) ? pthread_getspecific(sTlsKeys[i]) : NULL;
}

BOOL MoveFileA(const char *from, const char *to)
{
    char a[1024], b[1024];

    arm_path(from, a, sizeof(a));
    arm_path(to, b, sizeof(b));
    return rename(a, b) == 0;
}

int _stricmp(const char *a, const char *b)
{
    return strcasecmp(a, b);
}

void D3DDevice_BlockUntilVerticalBlank(void)
{
    usleep(16000);
}
