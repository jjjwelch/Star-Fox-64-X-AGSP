/* xtl.h -- the slice of Win32 / the Xbox XDK that Platform/xbox uses, for
 * the ARM console build. winshim.c implements it on POSIX. Only what the
 * port calls is here. */
#ifndef ARM_XTL_H
#define ARM_XTL_H

#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include <string.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WINAPI
#define CALLBACK
#define __cdecl
#define __stdcall
#define CONST const
#define MAX_PATH 260
#define INFINITE 0xFFFFFFFFu
#define TRUE 1
#define FALSE 0

typedef int32_t BOOL;
typedef unsigned char UCHAR;
typedef void VOID;
typedef uint64_t ULONGLONG;
typedef int64_t LONGLONG;
#ifndef TRUNCATE_EXISTING
#define TRUNCATE_EXISTING 5
#endif
#ifndef INVALID_FILE_SIZE
#define INVALID_FILE_SIZE 0xFFFFFFFFu
#endif
typedef uint32_t DWORD;
typedef uint16_t WORD;
typedef uint8_t BYTE;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef uint32_t UINT;
typedef int16_t SHORT;
typedef uint16_t USHORT;
typedef void *LPVOID;
typedef void *PVOID;
typedef const void *LPCVOID;
typedef const char *LPCSTR;
typedef char *LPSTR;
typedef uintptr_t ULONG_PTR;
typedef void *HANDLE;
typedef int32_t HRESULT;
typedef LONG *PLONG;
typedef DWORD *LPDWORD;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define INVALID_SET_FILE_POINTER ((DWORD)-1)
#define ERROR_SUCCESS 0
#define ERROR_IO_PENDING 997
#define WAIT_OBJECT_0 0
#define WAIT_TIMEOUT 258
#define WAIT_FAILED 0xFFFFFFFFu
#define FAILED(h) ((HRESULT)(h) < 0)
#define SUCCEEDED(h) ((HRESULT)(h) >= 0)

#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2

#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define PAGE_READWRITE 4
#define CREATE_SUSPENDED 4

#define THREAD_PRIORITY_IDLE (-15)
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
#define THREAD_PRIORITY_NORMAL 0
#define THREAD_PRIORITY_ABOVE_NORMAL 1
#define THREAD_PRIORITY_HIGHEST 2
#define THREAD_PRIORITY_TIME_CRITICAL 15

#define EXCEPTION_CONTINUE_SEARCH 0

typedef union _LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; } u;
    int64_t QuadPart;
} LARGE_INTEGER;
typedef union _ULARGE_INTEGER {
    struct { DWORD LowPart; DWORD HighPart; } u;
    uint64_t QuadPart;
} ULARGE_INTEGER;
typedef struct _FILETIME { DWORD dwLowDateTime; DWORD dwHighDateTime; } FILETIME;
typedef struct _SYSTEMTIME {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME;
typedef struct _WIN32_FIND_DATAA {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
    DWORD dwReserved0, dwReserved1;
    char cFileName[MAX_PATH];
    char cAlternateFileName[14];
} WIN32_FIND_DATAA;
typedef struct _MEMORYSTATUS {
    DWORD dwLength, dwMemoryLoad;
    size_t dwTotalPhys, dwAvailPhys, dwTotalPageFile, dwAvailPageFile,
           dwTotalVirtual, dwAvailVirtual;
} MEMORYSTATUS;
typedef struct _CRITICAL_SECTION { void *impl[8]; } CRITICAL_SECTION;
typedef struct _SECURITY_ATTRIBUTES SECURITY_ATTRIBUTES;
typedef DWORD (WINAPI *LPTHREAD_START_ROUTINE)(LPVOID);

void InitializeCriticalSection(CRITICAL_SECTION *cs);
void DeleteCriticalSection(CRITICAL_SECTION *cs);
void EnterCriticalSection(CRITICAL_SECTION *cs);
void LeaveCriticalSection(CRITICAL_SECTION *cs);
BOOL TryEnterCriticalSection(CRITICAL_SECTION *cs);
DWORD TlsAlloc(void);
BOOL TlsSetValue(DWORD i, LPVOID v);
LPVOID TlsGetValue(DWORD i);
BOOL MoveFileA(const char *from, const char *to);
int _stricmp(const char *a, const char *b);
void D3DDevice_BlockUntilVerticalBlank(void);

LONG InterlockedCompareExchange(volatile LONG *d, LONG exch, LONG cmp);
LONG InterlockedExchange(volatile LONG *d, LONG v);
LONG InterlockedIncrement(volatile LONG *d);

void Sleep(DWORD ms);
BOOL QueryPerformanceCounter(LARGE_INTEGER *c);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f);
void OutputDebugStringA(const char *s);
DWORD GetCurrentThreadId(void);

HANDLE CreateThread(SECURITY_ATTRIBUTES *sa, DWORD stack, LPTHREAD_START_ROUTINE fn,
                    LPVOID arg, DWORD flags, DWORD *id);
DWORD ResumeThread(HANDLE h);
BOOL SetThreadPriority(HANDLE h, int prio);
void ExitThread(DWORD code);
HANDLE CreateEvent(SECURITY_ATTRIBUTES *sa, BOOL manual, BOOL initial, const char *name);
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);
HANDLE CreateSemaphore(SECURITY_ATTRIBUTES *sa, LONG initial, LONG max, const char *name);
BOOL ReleaseSemaphore(HANDLE h, LONG n, LONG *prev);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
BOOL CloseHandle(HANDLE h);

LPVOID VirtualAlloc(LPVOID addr, size_t size, DWORD type, DWORD prot);
void GlobalMemoryStatus(MEMORYSTATUS *ms);
BOOL IsBadReadPtr(const void *p, size_t n);

HANDLE CreateFileA(const char *name, DWORD access, DWORD share, SECURITY_ATTRIBUTES *sa,
                   DWORD disp, DWORD flags, HANDLE tmpl);
BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, void *ov);
BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, void *ov);
DWORD SetFilePointer(HANDLE h, LONG lo, LONG *hi, DWORD method);
DWORD GetFileSize(HANDLE h, DWORD *hi);
BOOL FlushFileBuffers(HANDLE h);
BOOL DeleteFileA(const char *name);
BOOL CreateDirectoryA(const char *name, SECURITY_ATTRIBUTES *sa);
DWORD GetFileAttributesA(const char *name);
HANDLE FindFirstFileA(const char *pattern, WIN32_FIND_DATAA *fd);
BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA *fd);
BOOL FindClose(HANDLE h);
BOOL GetDiskFreeSpaceExA(const char *dir, ULARGE_INTEGER *avail, ULARGE_INTEGER *total,
                         ULARGE_INTEGER *freeb);
void GetSystemTimeAsFileTime(FILETIME *ft);
BOOL FileTimeToLocalFileTime(const FILETIME *in, FILETIME *out);
BOOL FileTimeToSystemTime(const FILETIME *ft, SYSTEMTIME *st);

/* the Xbox's save game: U:\ is the "save" folder next to the program */
DWORD XCreateSaveGame(const char *root, const wchar_t *name, DWORD disp, DWORD flags,
                      char *path, UINT pathlen);
void XLaunchNewImage(const char *a, void *b);

/* map an Xbox path ("D:\data\x", "U:\...") to the host's */
const char *arm_path(const char *p, char *out, size_t n);

#ifdef __cplusplus
}
#endif
#endif
