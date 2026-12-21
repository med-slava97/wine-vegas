/* GITOWNER_TRACE v1: diagnostic only. Included after WINE_DEFAULT_DEBUG_CHANNEL(ole).
 * This file wraps handle operations in this translation unit only.
 * No handle is duplicated, closed or acquired except by the original call.
 */
#ifndef WINE_GITOWNER_TRACE_H
#define WINE_GITOWNER_TRACE_H

#include "winternl.h"

WINE_DECLARE_DEBUG_CHANNEL(gitowner);

static inline BOOL gitowner_trace_DuplicateHandle(HANDLE srcproc, HANDLE src,
                                                   HANDLE dstproc, LPHANDLE dst,
                                                   DWORD access, BOOL inherit, DWORD options,
                                                   const char *site, unsigned int line)
{
    BOOL ret = DuplicateHandle(srcproc, src, dstproc, dst, access, inherit, options);
    DWORD error = GetLastError();
    TRACE_(gitowner)("GITOWNER_TRACE event=duplicate pid=%lu tid=%lu at=%s:%u ok=%u srcproc=%p src=%p dstproc=%p dst=%p access=%#lx flags=%#lx error=%lu\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, ret,
                     srcproc, src, dstproc, ret && dst ? *dst : NULL, access, options, error);
    SetLastError(error);
    return ret;
}

static inline BOOL gitowner_trace_CloseHandle(HANDLE handle, const char *site, unsigned int line)
{
    BOOL ret = CloseHandle(handle);
    DWORD error = GetLastError();
    TRACE_(gitowner)("GITOWNER_TRACE event=close pid=%lu tid=%lu at=%s:%u ok=%u handle=%p error=%lu\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, ret, handle, error);
    SetLastError(error);
    return ret;
}

static inline HANDLE gitowner_trace_CreateEventW(LPSECURITY_ATTRIBUTES attr, BOOL manual,
                                                 BOOL initial, LPCWSTR name,
                                                 const char *site, unsigned int line)
{
    HANDLE h = CreateEventW(attr, manual, initial, name);
    DWORD error = GetLastError();
    TRACE_(gitowner)("GITOWNER_TRACE event=create_event pid=%lu tid=%lu at=%s:%u handle=%p manual=%u initial=%u error=%lu\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, h, manual, initial, error);
    SetLastError(error);
    return h;
}

static inline HANDLE gitowner_trace_CreateEventA(LPSECURITY_ATTRIBUTES attr, BOOL manual,
                                                 BOOL initial, LPCSTR name,
                                                 const char *site, unsigned int line)
{
    HANDLE h = CreateEventA(attr, manual, initial, name);
    DWORD error = GetLastError();
    TRACE_(gitowner)("GITOWNER_TRACE event=create_event pid=%lu tid=%lu at=%s:%u handle=%p manual=%u initial=%u error=%lu\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, h, manual, initial, error);
    SetLastError(error);
    return h;
}

static inline HANDLE gitowner_trace_CreateMutexW(LPSECURITY_ATTRIBUTES attr, BOOL owner,
                                                 LPCWSTR name, const char *site, unsigned int line)
{
    HANDLE h = CreateMutexW(attr, owner, name);
    DWORD error = GetLastError();
    TRACE_(gitowner)("GITOWNER_TRACE event=create_mutex pid=%lu tid=%lu at=%s:%u handle=%p owner=%u error=%lu\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, h, owner, error);
    SetLastError(error);
    return h;
}

static inline HANDLE gitowner_trace_CreateMutexA(LPSECURITY_ATTRIBUTES attr, BOOL owner,
                                                 LPCSTR name, const char *site, unsigned int line)
{
    HANDLE h = CreateMutexA(attr, owner, name);
    DWORD error = GetLastError();
    TRACE_(gitowner)("GITOWNER_TRACE event=create_mutex pid=%lu tid=%lu at=%s:%u handle=%p owner=%u error=%lu\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, h, owner, error);
    SetLastError(error);
    return h;
}

static inline HANDLE gitowner_trace_OpenThread(DWORD access, BOOL inherit, DWORD tid,
                                                const char *site, unsigned int line)
{
    HANDLE h = OpenThread(access, inherit, tid);
    DWORD error = GetLastError();
    TRACE_(gitowner)("GITOWNER_TRACE event=open_thread pid=%lu tid=%lu at=%s:%u handle=%p target_tid=%lu access=%#lx error=%lu\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, h, tid, access, error);
    SetLastError(error);
    return h;
}

static inline HANDLE gitowner_trace_CreateThread(LPSECURITY_ATTRIBUTES attr, SIZE_T stack,
                                                LPTHREAD_START_ROUTINE start, LPVOID param,
                                                DWORD flags, LPDWORD tid, const char *site, unsigned int line)
{
    HANDLE h = CreateThread(attr, stack, start, param, flags, tid);
    DWORD error = GetLastError();
    TRACE_(gitowner)("GITOWNER_TRACE event=create_thread pid=%lu tid=%lu at=%s:%u handle=%p target_tid=%lu flags=%#lx error=%lu\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, h, h && tid ? *tid : 0,
                     flags, error);
    SetLastError(error);
    return h;
}

static inline NTSTATUS gitowner_trace_NtClose(HANDLE handle, const char *site, unsigned int line)
{
    NTSTATUS status = NtClose(handle);
    TRACE_(gitowner)("GITOWNER_TRACE event=ntclose pid=%lu tid=%lu at=%s:%u handle=%p status=%#lx\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, handle, (unsigned long)status);
    return status;
}

static inline NTSTATUS gitowner_trace_NtDuplicateObject(HANDLE srcproc, HANDLE src,
                                                        HANDLE dstproc, PHANDLE dst,
                                                        ACCESS_MASK access, ULONG attrs, ULONG opts,
                                                        const char *site, unsigned int line)
{
    NTSTATUS status = NtDuplicateObject(srcproc, src, dstproc, dst, access, attrs, opts);
    TRACE_(gitowner)("GITOWNER_TRACE event=ntduplicate pid=%lu tid=%lu at=%s:%u status=%#lx srcproc=%p src=%p dstproc=%p dst=%p access=%#lx options=%#lx\n",
                     GetCurrentProcessId(), GetCurrentThreadId(), site, line, (unsigned long)status,
                     srcproc, src, dstproc, status >= 0 && dst ? *dst : NULL, (unsigned long)access, (unsigned long)opts);
    return status;
}

/* Macro expansion preserves function-local callsite and original call arguments. */
#define DuplicateHandle(a,b,c,d,e,f,g) gitowner_trace_DuplicateHandle((a),(b),(c),(d),(e),(f),(g),__func__,__LINE__)
#define CloseHandle(a) gitowner_trace_CloseHandle((a),__func__,__LINE__)
#define CreateEventW(a,b,c,d) gitowner_trace_CreateEventW((a),(b),(c),(d),__func__,__LINE__)
#define CreateEventA(a,b,c,d) gitowner_trace_CreateEventA((a),(b),(c),(d),__func__,__LINE__)
#define CreateMutexW(a,b,c) gitowner_trace_CreateMutexW((a),(b),(c),__func__,__LINE__)
#define CreateMutexA(a,b,c) gitowner_trace_CreateMutexA((a),(b),(c),__func__,__LINE__)
#define OpenThread(a,b,c) gitowner_trace_OpenThread((a),(b),(c),__func__,__LINE__)
#define CreateThread(a,b,c,d,e,f) gitowner_trace_CreateThread((a),(b),(c),(d),(e),(f),__func__,__LINE__)
#define NtClose(a) gitowner_trace_NtClose((a),__func__,__LINE__)
#define NtDuplicateObject(a,b,c,d,e,f,g) gitowner_trace_NtDuplicateObject((a),(b),(c),(d),(e),(f),(g),__func__,__LINE__)

#endif
