/*
 * Implementation of the StdGlobalInterfaceTable object
 *
 * The GlobalInterfaceTable (GIT) object is used to marshal interfaces between
 * threading apartments (contexts). When you want to pass an interface but not
 * as a parameter, it wouldn't get marshalled automatically, so you can use this
 * object to insert the interface into a table, and you get back a cookie.
 * Then when it's retrieved, it'll be unmarshalled into the right apartment.
 *
 * Copyright 2003 Mike Hearn <mike@theoretic.com>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "objbase.h"
#include "ole2.h"
#include "winerror.h"

#include "compobj_private.h" 

#include "wine/list.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ole);

/* GITOWNER_TRACE_V1_BEGIN */
#include "gitowner_trace.h"
/* GITOWNER_TRACE_V1_END */

/****************************************************************************
 * StdGlobalInterfaceTable definition
 *
 * This class implements IGlobalInterfaceTable and is a process-wide singleton
 * used for marshalling interfaces between threading apartments using cookies.
 */

/* Each entry in the linked list of GIT entries */
typedef struct StdGITEntry
{
  DWORD cookie;
  IID iid;         /* IID of the interface */
  IStream* stream; /* Holds the marshalled interface */
    struct git_keepalive_ref *git_keepalive_ref;

  struct list entry;
} StdGITEntry;

/* Class data */
typedef struct StdGlobalInterfaceTableImpl
{
  IGlobalInterfaceTable IGlobalInterfaceTable_iface;

  struct list list;
  ULONG nextCookie;
  
} StdGlobalInterfaceTableImpl;

static IGlobalInterfaceTable *std_git;

static CRITICAL_SECTION git_section;
static CRITICAL_SECTION_DEBUG critsect_debug =
{
    0, 0, &git_section,
    { &critsect_debug.ProcessLocksList, &critsect_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": global interface table") }
};
static CRITICAL_SECTION git_section = { &critsect_debug, -1, 0, 0, 0, 0 };


/*
 * GIT_KEEPALIVE_V4: experimental Wine standard COM proxy lifetime compatibility.
 *
 * A retained raw proxy interface belongs to its registering COM apartment.
 * For foreign-apartment Revoke, mark a release pending and PostMessage to a
 * private message-only window on that apartment. This NEVER synchronously
 * invokes a blocked foreign STA. An IInitializeSpy releases all outstanding
 * references in PreUninitialize(1), while the original context still exists.
 *
 * Revoke the per-thread spy after the final CoUninitialize and release the
 * owner when all users have dropped references. If a thread terminates without
 * CoUninitialize, a later notification can close its thread handle but cannot
 * release proxies in the dead apartment.
 */

#define GIT_V4_RELEASE_MESSAGE (WM_APP + 0x672)

struct git_keepalive_owner;

struct git_keepalive_ref
{
    struct list link; /* owned by git_keepalive_owner */
    struct git_keepalive_owner *owner;
    StdGITEntry *entry; /* NULL when cookie has been revoked */
    IUnknown *proxy;
    BOOL pending;
};

struct git_keepalive_owner
{
    IInitializeSpy IInitializeSpy_iface;
    LONG refcount;
    struct list owner_link;
    struct list refs;
    DWORD thread_id;
    ULONG_PTR context_token;
    HWND hwnd;
    ULARGE_INTEGER spy_cookie;
    BOOL shutting_down;
    BOOL listed;
    BOOL revoking;
    HANDLE thread_handle;
};

static struct list git_v4_owners = LIST_INIT(git_v4_owners);
static LONG git_v4_acquired, git_v4_released, git_v4_at_shutdown;
static const WCHAR git_v4_window_class[] = L"WineOle32GITKeepaliveV4";

/* GIT_BRIDGE_V1_PATCH: diagnostic ONLY; no COM calls introduced. */
static BOOL git_bridge_trace(void)
{
    char x[2];
    return GetEnvironmentVariableA("WINE_GIT_BRIDGE_TRACE", x, sizeof(x)) == 1 && x[0] == '1';
}

static BOOL git_keepalive_v4_is_proxy(IUnknown *iface)
{
    IClientSecurity *security = NULL;
    HRESULT hr = IUnknown_QueryInterface(iface, &IID_IClientSecurity, (void **)&security);
    if (FAILED(hr) || !security) return FALSE;
    if (git_bridge_trace())
        WARN("GIT_BRIDGE_V1 event=probe pid=%lu tid=%lu raw=%p security=%p\n",
             GetCurrentProcessId(), GetCurrentThreadId(), iface, security);
    IClientSecurity_Release(security);
    return TRUE;
}

static struct git_keepalive_owner *git_v4_owner_from_spy(IInitializeSpy *iface)
{
    return CONTAINING_RECORD(iface, struct git_keepalive_owner, IInitializeSpy_iface);
}

/* Drain ONLY on the registering COM context. git_section is not held while
 * calling IUnknown::Release because that call may re-enter the GIT. */
/* GIT_OWNER_FLOW_V1_PATCH: observations only, not a cleanup callback. */
static BOOL git_owner_flow_trace(void)
{
    char enabled[2];
    return GetEnvironmentVariableA("WINE_GIT_OWNER_FLOW_TRACE", enabled, sizeof(enabled)) == 1 && enabled[0] == '1';
}

static void git_v4_drain(struct git_keepalive_owner *owner, BOOL all, const char *reason)
{
    struct git_keepalive_ref *ref, *next;
    struct list detached;
    LONG count = 0;

    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=drain_begin pid=%lu tid=%lu owner=%p origin_tid=%lu all=%u reason=%s\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, all, reason);
    list_init(&detached);
    EnterCriticalSection(&git_section);
    LIST_FOR_EACH_ENTRY_SAFE(ref, next, &owner->refs, struct git_keepalive_ref, link)
    {
        if (!all && !ref->pending) continue;
        list_remove(&ref->link);
        if (ref->entry) ref->entry->git_keepalive_ref = NULL;
        ref->entry = NULL;
        list_add_tail(&detached, &ref->link);
    }
    LeaveCriticalSection(&git_section);

    LIST_FOR_EACH_ENTRY_SAFE(ref, next, &detached, struct git_keepalive_ref, link)
    {
        list_remove(&ref->link);
        TRACE("GIT_CTX_V4 release %s ptr %p owner_tid %#lx caller %#lx\n",
              reason, ref->proxy, owner->thread_id, GetCurrentThreadId());
        if (git_bridge_trace())
            WARN("GIT_BRIDGE_V1 event=drain pid=%lu tid=%lu dead_tid=%lu owner=%p ref=%p raw=%p\n",
                 GetCurrentProcessId(), GetCurrentThreadId(), owner->thread_id, owner, ref, ref->proxy);
        if (git_owner_flow_trace())
            WARN("GIT_OWNER_FLOW_V1 event=release_begin pid=%lu tid=%lu owner=%p origin_tid=%lu ref=%p raw=%p all=%u reason=%s\n",
                 GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, ref, ref->proxy, all, reason);
        IUnknown_Release(ref->proxy);
        if (git_owner_flow_trace())
            WARN("GIT_OWNER_FLOW_V1 event=release_done pid=%lu tid=%lu owner=%p origin_tid=%lu ref=%p all=%u reason=%s\n",
                 GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, ref, all, reason);
        InterlockedIncrement(&git_v4_released);
        if (all) InterlockedIncrement(&git_v4_at_shutdown);
        free(ref);
        count++;
    }
    if (count) TRACE("GIT_CTX_V4 drained %ld (%s), total_acquired %ld total_released %ld\n",
                     count, reason, git_v4_acquired, git_v4_released);
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=drain_end pid=%lu tid=%lu owner=%p origin_tid=%lu released=%ld all=%u reason=%s\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, count, all, reason);
}

static HRESULT WINAPI git_v4_spy_QueryInterface(IInitializeSpy *iface, REFIID riid, void **obj)
{
    if (!obj) return E_POINTER;
    *obj = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInitializeSpy))
    {
        *obj = iface;
        if (git_owner_flow_trace())
            WARN("GIT_OWNER_CALLSITE_V1 event=qi_enter pid=%lu tid=%lu iface=%p caller=%p\n",
                 GetCurrentProcessId(), GetCurrentThreadId(), iface, __builtin_return_address(0));
        IInitializeSpy_AddRef(iface);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI git_v4_spy_AddRef(IInitializeSpy *iface)
{
    struct git_keepalive_owner *owner = git_v4_owner_from_spy(iface);
    ULONG refs = InterlockedIncrement(&owner->refcount);
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=spy_addref pid=%lu tid=%lu owner=%p origin_tid=%lu spy_refs=%lu\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, refs);
    /* GIT_OWNER_CALLSITE_V1: return address of the direct AddRef caller.
     * No stack walking, module-loader query or new COM calls. */
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_CALLSITE_V1 event=addref pid=%lu tid=%lu owner=%p origin_tid=%lu spy_refs=%lu caller=%p\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, refs,
             __builtin_return_address(0));
    return refs;
}

static ULONG WINAPI git_v4_spy_Release(IInitializeSpy *iface)
{
    struct git_keepalive_owner *owner = git_v4_owner_from_spy(iface);
    DWORD tid = owner->thread_id;
    ULONG_PTR owner_addr = (ULONG_PTR)owner;
    ULONG count;

    TRACE_(gitowner)("GITOWNER_TRACE event=func_enter func=%s pid=%lu tid=%lu\n",
                     __func__, GetCurrentProcessId(), GetCurrentThreadId());
    count = InterlockedDecrement(&owner->refcount);
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=spy_release pid=%lu tid=%lu owner=%p origin_tid=%lu spy_refs=%lu\n",
             GetCurrentProcessId(), GetCurrentThreadId(), (void *)owner_addr, tid, count);
    if (!count)
    {
        /* Reached only once registration, the owner-list reference and any
         * in-flight revoke notifier pins have all been released. */
        TRACE("GIT_CTX_V4_CLEANUP event=owner_freed tid %#lx handle %p\n",
              owner->thread_id, owner->thread_handle);
        if (owner->thread_handle) CloseHandle(owner->thread_handle);
        free(owner);
    }
    return count;
}

static HRESULT WINAPI git_v4_spy_PreInitialize(IInitializeSpy *iface, DWORD model, DWORD refs)
{
    return S_OK;
}

static HRESULT WINAPI git_v4_spy_PostInitialize(IInitializeSpy *iface, HRESULT hr, DWORD model, DWORD refs)
{
    return S_OK;
}

static HRESULT WINAPI git_v4_spy_PreUninitialize(IInitializeSpy *iface, DWORD refs)
{
    struct git_keepalive_owner *owner = git_v4_owner_from_spy(iface);
    HWND hwnd;

    TRACE_(gitowner)("GITOWNER_TRACE event=func_enter func=%s pid=%lu tid=%lu\n",
                     __func__, GetCurrentProcessId(), GetCurrentThreadId());
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=pre_enter pid=%lu tid=%lu owner=%p origin_tid=%lu refs_arg=%lu spy_refs=%ld shutting=%u token=%Ix\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, refs,
             ReadNoFence(&owner->refcount), owner->shutting_down, owner->context_token);
    if (refs != 1 || owner->shutting_down) return S_OK;

    TRACE("GIT_CTX_V4 PreUninitialize origin %#lx token %Ix\n", owner->thread_id,
          owner->context_token);
    EnterCriticalSection(&git_section);
    owner->shutting_down = TRUE;
    hwnd = owner->hwnd;
    owner->hwnd = NULL;
    owner->context_token = 0;
    LeaveCriticalSection(&git_section);
    /* No git_section across Release or DestroyWindow. */
    git_v4_drain(owner, TRUE, "apartment-shutdown");
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=pre_drained pid=%lu tid=%lu owner=%p origin_tid=%lu shutting=%u\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, owner->shutting_down);
    if (hwnd) DestroyWindow(hwnd);
    return S_OK;
}

static HRESULT WINAPI git_v4_spy_PostUninitialize(IInitializeSpy *iface, DWORD refs)
{
    struct git_keepalive_owner *owner = git_v4_owner_from_spy(iface);
    HRESULT hr;
    BOOL retire = FALSE;

    TRACE_(gitowner)("GITOWNER_TRACE event=func_enter func=%s pid=%lu tid=%lu\n",
                     __func__, GetCurrentProcessId(), GetCurrentThreadId());

    if (refs) return S_OK;

    EnterCriticalSection(&git_section);
    if (owner->listed && owner->shutting_down && !owner->revoking &&
        !owner->hwnd && !owner->context_token && list_empty(&owner->refs))
    {
        owner->revoking = TRUE;
        retire = TRUE;
    }
    LeaveCriticalSection(&git_section);
    if (!retire) return S_OK;

    /* A callback is active. Keep an extra local pin while revoking the spy,
     * unlinking the owner and releasing its list reference. Wine's spy-list
     * walker postpones removal while callback iteration is in progress. */
    IInitializeSpy_AddRef(iface);
    TRACE("GIT_CTX_V4_CLEANUP event=revoke_begin tid %#lx refs %lu\n",
          owner->thread_id, refs);
    hr = CoRevokeInitializeSpy(owner->spy_cookie);
    if (SUCCEEDED(hr))
    {
        EnterCriticalSection(&git_section);
        list_remove(&owner->owner_link);
        owner->listed = FALSE;
        LeaveCriticalSection(&git_section);
        TRACE("GIT_CTX_V4_CLEANUP event=revoke_ok tid %#lx\n", owner->thread_id);
        /* Drop the owner-list reference. Any pinned notifier still owns a
         * separate reference and may safely complete asynchronously. */
        IInitializeSpy_Release(iface);
    }
    else
    {
        EnterCriticalSection(&git_section);
        owner->revoking = FALSE;
        LeaveCriticalSection(&git_section);
        WARN("GIT_CTX_V4_CLEANUP event=revoke_failed tid %#lx hr %#lx\n",
             owner->thread_id, hr);
    }
    /* No access to owner or iface after this final callback pin release. */
    IInitializeSpy_Release(iface);
    return S_OK;
}

static const IInitializeSpyVtbl git_v4_spy_vtbl =
{
    git_v4_spy_QueryInterface,
    git_v4_spy_AddRef,
    git_v4_spy_Release,
    git_v4_spy_PreInitialize,
    git_v4_spy_PostInitialize,
    git_v4_spy_PreUninitialize,
    git_v4_spy_PostUninitialize
};

static LRESULT CALLBACK git_v4_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct git_keepalive_owner *owner;
    ULONG_PTR token = 0;
    if (msg == WM_NCCREATE)
    {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (msg == GIT_V4_RELEASE_MESSAGE)
    {
        owner = (struct git_keepalive_owner *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (owner && !owner->shutting_down && owner->thread_id == GetCurrentThreadId() &&
            SUCCEEDED(CoGetContextToken(&token)) && token == owner->context_token)
            git_v4_drain(owner, FALSE, "posted-message");
        else
            WARN("GIT_CTX_V4 message context mismatch: hwnd %p\n", hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static struct git_keepalive_owner *git_v4_find_owner(DWORD tid)
{
    struct git_keepalive_owner *owner;
    LIST_FOR_EACH_ENTRY(owner, &git_v4_owners, struct git_keepalive_owner, owner_link)
        if (owner->thread_id == tid && owner->thread_handle &&
            WaitForSingleObject(owner->thread_handle, 0) == WAIT_TIMEOUT) return owner;
    return NULL;
}

static HWND git_v4_make_window(struct git_keepalive_owner *owner)
{
    WNDCLASSW cls = {0};
    cls.lpfnWndProc = git_v4_wndproc;
    cls.hInstance = GetModuleHandleW(L"ole32.dll");
    cls.lpszClassName = git_v4_window_class;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return NULL;
    return CreateWindowExW(0, git_v4_window_class, L"", 0, 0, 0, 0, 0,
                           HWND_MESSAGE, NULL, cls.hInstance, owner);
}

static struct git_keepalive_owner *git_v4_create_owner(ULONG_PTR token)
{
    struct git_keepalive_owner *owner;
    HRESULT hr;
    owner = calloc(1, sizeof(*owner));
    if (!owner) return NULL;
    owner->IInitializeSpy_iface.lpVtbl = &git_v4_spy_vtbl;
    owner->refcount = 1; /* owner list lifetime */
    owner->thread_id = GetCurrentThreadId();
    owner->context_token = token;
    list_init(&owner->refs);
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                         &owner->thread_handle, 0, FALSE, DUPLICATE_SAME_ACCESS))
        goto fail;
    owner->hwnd = git_v4_make_window(owner);
    if (!owner->hwnd) goto fail;

    hr = CoRegisterInitializeSpy(&owner->IInitializeSpy_iface, &owner->spy_cookie);
    if (FAILED(hr))
    {
        WARN("GIT_CTX_V4 spy registration failed %#lx\n", hr);
        goto fail;
    }
    EnterCriticalSection(&git_section);
    list_add_tail(&git_v4_owners, &owner->owner_link);
    owner->listed = TRUE;
    LeaveCriticalSection(&git_section);
    TRACE("GIT_CTX_V4 owner created tid %#lx token %Ix hwnd %p\n", owner->thread_id,
          owner->context_token, owner->hwnd);
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=owner_created pid=%lu tid=%lu owner=%p origin_tid=%lu spy_refs=%ld spy=%p token=%Ix hwnd=%p thread_handle=%p\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, ReadNoFence(&owner->refcount),
             &owner->IInitializeSpy_iface, owner->context_token, owner->hwnd, owner->thread_handle);
    return owner;
fail:
    if (owner->hwnd) DestroyWindow(owner->hwnd);
    if (owner->thread_handle) CloseHandle(owner->thread_handle);
    free(owner);
    return NULL;
}

static struct git_keepalive_owner *git_v4_get_owner(ULONG_PTR token)
{
    struct git_keepalive_owner *owner;
    DWORD tid = GetCurrentThreadId();
    HWND hwnd;
    EnterCriticalSection(&git_section);
    owner = git_v4_find_owner(tid);
    LeaveCriticalSection(&git_section);
    if (!owner) return git_v4_create_owner(token);
    if (!owner->shutting_down && owner->context_token == token && owner->hwnd)
        return owner;
    if (!owner->shutting_down || owner->context_token || owner->hwnd)
    {
        WARN("GIT_CTX_V4 unexpected context change on tid %#lx: original %Ix new %Ix\n",
             tid, owner->context_token, token);
        return NULL;
    }
    /* Same OS thread entered a NEW COM apartment. Re-use the existing spy,
     * but give the new apartment a new private window and token. */
    hwnd = git_v4_make_window(owner);
    if (!hwnd) return NULL;
    EnterCriticalSection(&git_section);
    owner->hwnd = hwnd;
    owner->context_token = token;
    owner->shutting_down = FALSE;
    LeaveCriticalSection(&git_section);
    TRACE("GIT_CTX_V4 owner rearmed tid %#lx token %Ix hwnd %p\n", tid, token, hwnd);
    return owner;
}

static void git_keepalive_v4_acquire(StdGITEntry *entry, IUnknown *iface, REFIID iid)
{
    struct git_keepalive_ref *ref;
    struct git_keepalive_owner *owner;
    ULONG_PTR token = 0;

    entry->git_keepalive_ref = NULL;
    if (!git_keepalive_v4_is_proxy(iface)) return;
    if (FAILED(CoGetContextToken(&token)) || !token) return;
    owner = git_v4_get_owner(token);
    if (!owner) return;
    ref = calloc(1, sizeof(*ref));
    if (!ref) return;
    ref->entry = entry;
    ref->owner = owner;
    ref->proxy = iface;
    IUnknown_AddRef(iface);
    EnterCriticalSection(&git_section);
    if (owner->shutting_down)
    {
        LeaveCriticalSection(&git_section);
        IUnknown_Release(iface);
        free(ref);
        return;
    }
    entry->git_keepalive_ref = ref;
    list_add_tail(&owner->refs, &ref->link);
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=acquire_link pid=%lu tid=%lu owner=%p origin_tid=%lu ref=%p raw=%p entry=%p\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id, ref, ref->proxy, entry);
    InterlockedIncrement(&git_v4_acquired);
    LeaveCriticalSection(&git_section);
    if (git_bridge_trace())
        WARN("GIT_BRIDGE_V1 event=acquire pid=%lu tid=%lu dead_tid=%lu owner=%p ref=%p raw=%p\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner->thread_id, owner, ref, iface);
    TRACE("GIT_CTX_V4 acquired iid %s ptr %p tid %#lx token %Ix\n", debugstr_guid(iid),
          iface, owner->thread_id, token);
}

/* Must run under git_section, after removing the cookie from the GIT list. */
static struct git_keepalive_owner *git_keepalive_v4_mark_revoked(StdGITEntry *entry)
{
    struct git_keepalive_ref *ref = entry->git_keepalive_ref;
    if (!ref) return NULL;
    if (git_bridge_trace())
        WARN("GIT_BRIDGE_V1 event=revoke pid=%lu tid=%lu dead_tid=%lu owner=%p ref=%p raw=%p\n",
             GetCurrentProcessId(), GetCurrentThreadId(), ref->owner->thread_id, ref->owner, ref, ref->proxy);
    ref->pending = TRUE;
    ref->entry = NULL;
    entry->git_keepalive_ref = NULL;
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=mark_revoked pid=%lu tid=%lu owner=%p origin_tid=%lu ref=%p raw=%p pending=%u\n",
             GetCurrentProcessId(), GetCurrentThreadId(), ref->owner, ref->owner->thread_id,
             ref, ref->proxy, ref->pending);
    /* Caller leaves git_section before notifying. Retain the owner until
     * git_keepalive_v4_notify() finishes: PostUninitialize may run meanwhile. */
    IInitializeSpy_AddRef(&ref->owner->IInitializeSpy_iface);
    return ref->owner;
}


/* GIT_DEAD_OWNER_V2_PATCH */
/* Thread HANDLE only. NEVER IUnknown_Release / CoRevokeInitializeSpy here.
 * The caller is a live thread from git_keepalive_v4_notify(), never DllMain.
 * Holding git_section over CloseHandle prevents duplicate closes and Win32
 * HANDLE value reuse before owner->thread_handle is cleared. The section is
 * NOT held over COM callbacks, PostMessage or any user-supplied code. */
static BOOL git_dead_owner_v2_reap_handle(struct git_keepalive_owner *owner)
{
    HANDLE attempted_handle = NULL;
    DWORD wait_status = WAIT_FAILED;
    DWORD wait_error = 0;
    DWORD close_error = 0;
    DWORD dead_tid = 0;
    DWORD retained_refs = 0;
    BOOL attempted_wait = FALSE;
    BOOL attempted_close = FALSE;
    BOOL closed = FALSE;
    BOOL skip_dead_notify = FALSE;
    struct git_keepalive_ref *ref;

    EnterCriticalSection(&git_section);
    dead_tid = owner->thread_id;
    if (!owner->thread_handle)
    {
        /* Already reaped by a different notification. */
        skip_dead_notify = owner->shutting_down;
    }
    else
    {
        attempted_wait = TRUE;
        wait_status = WaitForSingleObject(owner->thread_handle, 0);
        if (wait_status == WAIT_FAILED) wait_error = GetLastError();
        if (wait_status == WAIT_OBJECT_0)
        {
            /* A signaled Thread HANDLE means the STA is terminated. */
            skip_dead_notify = TRUE;
            owner->shutting_down = TRUE;
            owner->hwnd = NULL;
            owner->context_token = 0;
            LIST_FOR_EACH_ENTRY(ref, &owner->refs, struct git_keepalive_ref, link)
                ++retained_refs;
            attempted_handle = owner->thread_handle;
            attempted_close = TRUE;
            /* No unlocked claim: failed CloseHandle must leave the original
             * owned handle intact for a later notification to retry. */
            closed = CloseHandle(attempted_handle);
            if (closed)
                owner->thread_handle = NULL;
            else
                close_error = GetLastError();
        }
    }
    LeaveCriticalSection(&git_section);

    if (attempted_close)
        TRACE("GIT_DEAD_OWNER_V2 event=thread_handle_reap pid=%lu tid=%lu dead_tid=%lu handle=%p closed=%u retained_refs=%lu error=%lu\n",
             GetCurrentProcessId(), GetCurrentThreadId(), dead_tid, attempted_handle,
             closed, retained_refs, close_error);
    if (attempted_wait && wait_status == WAIT_FAILED)
        WARN("GIT_DEAD_OWNER_V2 event=thread_wait_failed pid=%lu tid=%lu owner_tid=%lu error=%lu\n",
             GetCurrentProcessId(), GetCurrentThreadId(), dead_tid, wait_error);
    /* On CloseHandle(FALSE), do not PostMessage to a terminated apartment.
     * Future notifications will retry because thread_handle remains owned. */
    return skip_dead_notify;
}

/* GIT_OWNER_NOTIFY_V1_PATCH: diagnostic only; no COM cleanup here. */
static BOOL git_owner_notify_trace(void)
{
    char enabled[2];
    return GetEnvironmentVariableA("WINE_GIT_NOTIFY_TRACE", enabled, sizeof(enabled)) == 1 && enabled[0] == '1';
}

static void git_keepalive_v4_notify(struct git_keepalive_owner *owner)
{
    ULONG_PTR token = 0;
    HWND hwnd;

    TRACE_(gitowner)("GITOWNER_TRACE event=func_enter func=%s pid=%lu tid=%lu\n",
                     __func__, GetCurrentProcessId(), GetCurrentThreadId());
    if (!owner)
    {
        if (git_owner_notify_trace())
            WARN("GIT_OWNER_NOTIFY_V1 event=return pid=%lu tid=%lu owner=%p site=%u path=%s\n",
                 GetCurrentProcessId(), GetCurrentThreadId(), owner, 1, "null_owner");
        return;
    }
    if (git_owner_flow_trace())
        WARN("GIT_OWNER_FLOW_V1 event=notify_enter pid=%lu tid=%lu owner=%p origin_tid=%lu\n",
             GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id);
    if (git_dead_owner_v2_reap_handle(owner))
    {
        if (git_owner_notify_trace())
            WARN("GIT_OWNER_NOTIFY_V1 event=route pid=%lu tid=%lu owner=%p site=%u path=%s\n",
                 GetCurrentProcessId(), GetCurrentThreadId(), owner, 2, "dead_owner_reap");
        goto git_owner_balance_release;
    }
    EnterCriticalSection(&git_section);
    hwnd = owner->shutting_down ? NULL : owner->hwnd;
    LeaveCriticalSection(&git_section);
    if (hwnd) /* Original STA may already have drained in PreUninitialize. */
    {
        if (owner->thread_id == GetCurrentThreadId() &&
            SUCCEEDED(CoGetContextToken(&token)) && token == owner->context_token)
            git_v4_drain(owner, FALSE, "local-context");
        else if (!PostMessageW(hwnd, GIT_V4_RELEASE_MESSAGE, 0, 0))
            WARN("GIT_CTX_V4 async posting failed tid %#lx hwnd %p (PreUninitialize fallback)\n",
                 owner->thread_id, hwnd);
        else
            TRACE("GIT_CTX_V4 queued origin %#lx caller %#lx\n", owner->thread_id,
                  GetCurrentThreadId());
    }
    /* GIT_OWNER_BALANCE_V1_3_PATCH: protective owner ref; raw COM proxies untouched. */
    git_owner_balance_release:
    /* Matches the AddRef performed by git_keepalive_v4_mark_revoked(). */
    {
        ULONG_PTR notify_saved_owner = (ULONG_PTR)owner;
        ULONG notify_refs_after;
        if (git_owner_notify_trace())
            WARN("GIT_OWNER_NOTIFY_V1 event=release_before pid=%lu tid=%lu owner=%p origin_tid=%lu spy_refs=%ld\n",
                 GetCurrentProcessId(), GetCurrentThreadId(), owner, owner->thread_id,
                 ReadNoFence(&owner->refcount));
        notify_refs_after = IInitializeSpy_Release(&owner->IInitializeSpy_iface);
        if (git_owner_notify_trace())
            WARN("GIT_OWNER_NOTIFY_V1 event=release_after pid=%lu tid=%lu owner_addr=%Ix spy_refs=%lu\n",
                 GetCurrentProcessId(), GetCurrentThreadId(), notify_saved_owner, notify_refs_after);
    }
}

static inline StdGlobalInterfaceTableImpl *impl_from_IGlobalInterfaceTable(IGlobalInterfaceTable *iface)
{
  return CONTAINING_RECORD(iface, StdGlobalInterfaceTableImpl, IGlobalInterfaceTable_iface);
}

/***
 * A helper function to traverse the list and find the entry that matches the cookie.
 * Returns NULL if not found. Must be called inside git_section critical section.
 */
static StdGITEntry* StdGlobalInterfaceTable_FindEntry(StdGlobalInterfaceTableImpl* This,
                DWORD cookie)
{
  StdGITEntry* e;

  TRACE("%p, %#lx.\n", This, cookie);

  LIST_FOR_EACH_ENTRY(e, &This->list, StdGITEntry, entry) {
    if (e->cookie == cookie)
      return e;
  }

  TRACE("Entry not found\n");
  return NULL;
}

/***
 * Here's the boring boilerplate stuff for IUnknown
 */

static HRESULT WINAPI
StdGlobalInterfaceTable_QueryInterface(IGlobalInterfaceTable* iface,
               REFIID riid, void** ppvObject)
{
  /* Make sure silly coders can't crash us */
  if (ppvObject == 0) return E_INVALIDARG;

  *ppvObject = 0; /* assume we don't have the interface */

  /* Do we implement that interface? */
  if (IsEqualIID(&IID_IUnknown, riid) ||
      IsEqualIID(&IID_IGlobalInterfaceTable, riid))
  {
    *ppvObject = iface;
  }
  else
  {
    FIXME("(%s), not supported.\n", debugstr_guid(riid));
    return E_NOINTERFACE;
  }

  /* Now inc the refcount */
  IGlobalInterfaceTable_AddRef(iface);
  return S_OK;
}

static ULONG WINAPI
StdGlobalInterfaceTable_AddRef(IGlobalInterfaceTable* iface)
{
  return 1;
}

static ULONG WINAPI
StdGlobalInterfaceTable_Release(IGlobalInterfaceTable* iface)
{
  return 1;
}

/***
 * Now implement the actual IGlobalInterfaceTable interface
 */

static HRESULT WINAPI
StdGlobalInterfaceTable_RegisterInterfaceInGlobal(
               IGlobalInterfaceTable* iface, IUnknown* pUnk,
               REFIID riid, DWORD* pdwCookie)
{
  StdGlobalInterfaceTableImpl* const This = impl_from_IGlobalInterfaceTable(iface);
  IStream* stream = NULL;
  HRESULT hres;
  StdGITEntry* entry;
  LARGE_INTEGER zero;

  TRACE("iface=%p, pUnk=%p, riid=%s, pdwCookie=0x%p\n", iface, pUnk, debugstr_guid(riid), pdwCookie);

  if (pUnk == NULL) return E_INVALIDARG;
  
  /* marshal the interface */
  TRACE("About to marshal the interface\n");

  hres = CreateStreamOnHGlobal(0, TRUE, &stream);
  if (hres != S_OK) return hres;
  hres = CoMarshalInterface(stream, riid, pUnk, MSHCTX_INPROC, NULL, MSHLFLAGS_TABLESTRONG);
  if (hres != S_OK)
  {
    IStream_Release(stream);
    return hres;
  }

  zero.QuadPart = 0;
  IStream_Seek(stream, zero, STREAM_SEEK_SET, NULL);

  entry = malloc(sizeof(*entry));
  if (!entry)
  {
      CoReleaseMarshalData(stream);
      IStream_Release(stream);
      return E_OUTOFMEMORY;
  }

  git_keepalive_v4_acquire(entry, pUnk, riid);

  EnterCriticalSection(&git_section);
  
  entry->iid = *riid;
  entry->stream = stream;
  entry->cookie = This->nextCookie;
  This->nextCookie++; /* inc the cookie count */

  /* insert the new entry at the end of the list */
  list_add_tail(&This->list, &entry->entry);

  /* and return the cookie */
  *pdwCookie = entry->cookie;
  
  LeaveCriticalSection(&git_section);
  
  TRACE("Cookie is %#lx\n", entry->cookie);
  return S_OK;
}

static HRESULT WINAPI
StdGlobalInterfaceTable_RevokeInterfaceFromGlobal(
               IGlobalInterfaceTable* iface, DWORD dwCookie)
{
  StdGlobalInterfaceTableImpl* This = impl_from_IGlobalInterfaceTable(iface);
  StdGITEntry* entry;
  struct git_keepalive_owner *keepalive_owner;
  HRESULT hr;

  TRACE("%p, %#lx.\n", iface, dwCookie);

  EnterCriticalSection(&git_section);

  entry = StdGlobalInterfaceTable_FindEntry(This, dwCookie);
  if (entry == NULL) {
    TRACE("Entry not found\n");
    LeaveCriticalSection(&git_section);
    return E_INVALIDARG; /* not found */
  }

  list_remove(&entry->entry);
  keepalive_owner = git_keepalive_v4_mark_revoked(entry);

  LeaveCriticalSection(&git_section);
  
  /* Free the stream */
  hr = CoReleaseMarshalData(entry->stream);
  if (hr != S_OK)
  {
      WARN("Failed to release marshal data, hr = %#lx\n", hr);
  }
  IStream_Release(entry->stream);
  git_keepalive_v4_notify(keepalive_owner);
  free(entry);
  return hr;
}

static HRESULT WINAPI
StdGlobalInterfaceTable_GetInterfaceFromGlobal(
               IGlobalInterfaceTable* iface, DWORD dwCookie,
               REFIID riid, void **ppv)
{
  StdGlobalInterfaceTableImpl* This = impl_from_IGlobalInterfaceTable(iface);
  StdGITEntry* entry;
  HRESULT hres;
  IStream *stream;

  TRACE("%#lx, %s, %p.\n", dwCookie, debugstr_guid(riid), ppv);

  EnterCriticalSection(&git_section);

  entry = StdGlobalInterfaceTable_FindEntry(This, dwCookie);
  if (entry == NULL) {
    WARN("Entry for cookie %#lx not found\n", dwCookie);
    LeaveCriticalSection(&git_section);
    return E_INVALIDARG;
  }

  TRACE("entry=%p\n", entry);

  hres = IStream_Clone(entry->stream, &stream);

  LeaveCriticalSection(&git_section);

  if (hres != S_OK) {
    WARN("Failed to clone stream with error %#lx.\n", hres);
    return hres;
  }

  /* unmarshal the interface */
  hres = CoUnmarshalInterface(stream, riid, ppv);
  IStream_Release(stream);

  if (hres != S_OK) {
    WARN("Failed to unmarshal stream\n");
    return hres;
  }

  TRACE("ppv=%p\n", *ppv);
  return S_OK;
}

static const IGlobalInterfaceTableVtbl StdGlobalInterfaceTableImpl_Vtbl =
{
    StdGlobalInterfaceTable_QueryInterface,
    StdGlobalInterfaceTable_AddRef,
    StdGlobalInterfaceTable_Release,
    StdGlobalInterfaceTable_RegisterInterfaceInGlobal,
    StdGlobalInterfaceTable_RevokeInterfaceFromGlobal,
    StdGlobalInterfaceTable_GetInterfaceFromGlobal
};

HRESULT WINAPI GlobalInterfaceTable_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **obj)
{
    StdGlobalInterfaceTableImpl *git;

    if (!std_git)
    {
        git = malloc(sizeof(*git));
        if (!git) return E_OUTOFMEMORY;

        git->IGlobalInterfaceTable_iface.lpVtbl = &StdGlobalInterfaceTableImpl_Vtbl;
        list_init(&git->list);
        git->nextCookie = 0xf100; /* that's where windows starts, so that's where we start */

        if (InterlockedCompareExchangePointer((void **)&std_git, &git->IGlobalInterfaceTable_iface, NULL))
        {
            free(git);
        }
        else
            TRACE("Created the GIT %p\n", git);
    }

    return IGlobalInterfaceTable_QueryInterface(std_git, riid, obj);
}

void release_std_git(void)
{
    StdGlobalInterfaceTableImpl *git;
    StdGITEntry *entry, *entry2;

    if (!std_git) return;

    git = impl_from_IGlobalInterfaceTable(std_git);
    LIST_FOR_EACH_ENTRY_SAFE(entry, entry2, &git->list, StdGITEntry, entry)
    {
        list_remove(&entry->entry);

        CoReleaseMarshalData(entry->stream);
        IStream_Release(entry->stream);
        if (entry->git_keepalive_ref)
        {
            TRACE("GIT_CTX_V4 GIT teardown: held proxy %p (no foreign apartment callbacks)\n",
                  entry->git_keepalive_ref->proxy);
            entry->git_keepalive_ref->entry = NULL;
        }
        free(entry);
    }

    free(git);
}
