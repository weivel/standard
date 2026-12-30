#include "wire_stream.h"

#include "allocation.h"

#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <aclapi.h>
#include <bcrypt.h>

#define PIPE_BUFFER_SIZE (64 * 1024)
#define LONGEST_ENDPOINT 256
#define INSTANCE_COUNT WEIVEL_STANDARD_WIRE_CONNECTION_LIMIT

/** Read and write, but not FILE_CREATE_PIPE_INSTANCE, which FILE_GENERIC_WRITE carries as FILE_APPEND_DATA. */
#define CONNECTING_RIGHTS ((FILE_GENERIC_READ | FILE_GENERIC_WRITE) & ~(DWORD)FILE_CREATE_PIPE_INSTANCE)

static const wchar_t LOCAL_PIPE_PREFIX[] = L"\\\\.\\pipe\\";

typedef enum instance_state { INSTANCE_FREE = 0, INSTANCE_LISTENING = 1, INSTANCE_CONNECTED = 2 } instance_state;

/** How far an interrupt has ended a connected instance's traffic with the other end. */
typedef enum instance_ending { ENDING_NONE = 0, ENDING_DISCONNECTING = 1, ENDING_DISCONNECTED = 2 } instance_ending;

/** One instance of the pipe, made once and reused: a connection hands it back on close rather than ending it. */
typedef struct pipe_instance {
    HANDLE pipe;
    OVERLAPPED connecting;
    instance_state state;
    /** A client was there before the wait began, so the overlapped connect never ran. */
    int connected_at_once;
    /** Guarded by the listener's lock, as `state`; reset when the instance is handed back. */
    instance_ending ending;
    /** The stream closed while its interrupt's disconnect still ran, so that disconnect hands the instance back. */
    int closed_while_disconnecting;
} pipe_instance;

/**
 * Every instance the listener will ever have, made at listen while the listener alone could, then shared with the
 * connections holding one, so the last of them frees it.
 */
struct wire_stream_listener {
    SRWLOCK lock;
    LONG references;
    int closed;
    HANDLE stop_event;
    HANDLE freed_event;
    pipe_instance instances[INSTANCE_COUNT];
};

/** One handle with its own event per direction and one that interrupts every wait on it. */
struct wire_stream {
    HANDLE pipe;
    HANDLE read_event;
    HANDLE write_event;
    HANDLE stop_event;
    wire_stream_listener *pool;
    size_t instance;
};

static weivel_standard_wire_outcome failed(wire_stream_error *error, weivel_standard_wire_outcome outcome,
                                           const char *reason, DWORD code) {
    error->reason = reason;
    error->code = (long)code;
    return outcome;
}

/** The endpoint as UTF-16; refused when it is not a local pipe name, which keeps every remote pipe out. */
static weivel_standard_wire_outcome pipe_name_of(const char *endpoint, wchar_t **name, wire_stream_error *error) {
    size_t prefix_length = (sizeof LOCAL_PIPE_PREFIX / sizeof LOCAL_PIPE_PREFIX[0]) - 1;
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, endpoint, -1, NULL, 0);
    *name = NULL;
    if (count <= 1 || count > LONGEST_ENDPOINT) {
        return failed(error, WEIVEL_STANDARD_WIRE_MALFORMED, "the endpoint is not a local pipe name of UTF-8", 0);
    }
    *name = weivel_standard_memory_allocate((size_t)count * sizeof **name);
    if (*name == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, endpoint, -1, *name, count);
    if ((size_t)count - 1 <= prefix_length || wcsncmp(*name, LOCAL_PIPE_PREFIX, prefix_length) != 0 ||
        wcschr(*name + prefix_length, L'\\') != NULL) {
        weivel_standard_memory_release(*name);
        *name = NULL;
        return failed(error, WEIVEL_STANDARD_WIRE_MALFORMED,
                      "the endpoint is not a local pipe name, \\\\.\\pipe\\<name>", 0);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

/** This process's user, copied, freed with weivel_standard_memory_release. */
static PSID current_user(void) {
    HANDLE token;
    DWORD needed = 0;
    TOKEN_USER *user;
    PSID copy = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return NULL;
    }
    GetTokenInformation(token, TokenUser, NULL, 0, &needed);
    user = needed == 0 ? NULL : weivel_standard_memory_allocate(needed);
    if (user != NULL && GetTokenInformation(token, TokenUser, user, needed, &needed)) {
        DWORD length = GetLengthSid(user->User.Sid);
        copy = weivel_standard_memory_allocate(length);
        if (copy != NULL && !CopySid(length, copy, user->User.Sid)) {
            weivel_standard_memory_release(copy);
            copy = NULL;
        }
    }
    weivel_standard_memory_release(user);
    CloseHandle(token);
    return copy;
}

/** The rules a pipe's security follows: who is named, and with which rights. */
typedef struct pipe_access {
    PSID user;
    PSID owner_rights;
    BYTE owner_rights_buffer[SECURITY_MAX_SID_SIZE];
    BYTE making[512];
    BYTE kept[512];
    SECURITY_DESCRIPTOR descriptor;
} pipe_access;

/**
 * Two lists: the one the pipe is made with, granting the user everything a server needs, the right to make the
 * other instances among it; and the one it keeps, granting the user and the owner (through OWNER RIGHTS, which also
 * takes away the owner's implicit right to change the list) only reading and writing.
 */
static int describe_access(pipe_access *access) {
    DWORD owner_rights_size = sizeof access->owner_rights_buffer;
    PACL making = (PACL)access->making;
    PACL kept = (PACL)access->kept;
    access->user = current_user();
    access->owner_rights = (PSID)access->owner_rights_buffer;
    return access->user != NULL &&
           CreateWellKnownSid(WinCreatorOwnerRightsSid, NULL, access->owner_rights, &owner_rights_size) &&
           InitializeAcl(making, sizeof access->making, ACL_REVISION) &&
           AddAccessAllowedAce(making, ACL_REVISION, GENERIC_READ | GENERIC_WRITE | FILE_CREATE_PIPE_INSTANCE,
                               access->user) &&
           InitializeAcl(kept, sizeof access->kept, ACL_REVISION) &&
           AddAccessAllowedAce(kept, ACL_REVISION, CONNECTING_RIGHTS, access->user) &&
           AddAccessAllowedAce(kept, ACL_REVISION, CONNECTING_RIGHTS, access->owner_rights) &&
           InitializeSecurityDescriptor(&access->descriptor, SECURITY_DESCRIPTOR_REVISION) &&
           SetSecurityDescriptorOwner(&access->descriptor, access->user, FALSE) &&
           SetSecurityDescriptorDacl(&access->descriptor, TRUE, making, FALSE);
}

static HANDLE make_instance(const wchar_t *name, pipe_access *access, int first) {
    SECURITY_ATTRIBUTES attributes;
    DWORD open_mode =
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE | WRITE_DAC : 0);
    attributes.nLength = sizeof attributes;
    attributes.lpSecurityDescriptor = &access->descriptor;
    attributes.bInheritHandle = FALSE;
    return CreateNamedPipeW(name, open_mode,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                            PIPE_UNLIMITED_INSTANCES, PIPE_BUFFER_SIZE, PIPE_BUFFER_SIZE, 0, &attributes);
}

static void free_pool(wire_stream_listener *pool) {
    size_t at;
    for (at = 0; at < INSTANCE_COUNT; at++) {
        if (pool->instances[at].connecting.hEvent != NULL) {
            CloseHandle(pool->instances[at].connecting.hEvent);
        }
    }
    if (pool->stop_event != NULL) {
        CloseHandle(pool->stop_event);
    }
    if (pool->freed_event != NULL) {
        CloseHandle(pool->freed_event);
    }
    weivel_standard_memory_release(pool);
}

static void release_pool(wire_stream_listener *pool) {
    if (InterlockedDecrement(&pool->references) == 0) {
        free_pool(pool);
    }
}

static void close_instance(pipe_instance *instance) {
    if (instance->pipe != NULL && instance->pipe != INVALID_HANDLE_VALUE) {
        if (instance->state == INSTANCE_LISTENING) {
            DWORD ignored;
            CancelIoEx(instance->pipe, &instance->connecting);
            GetOverlappedResult(instance->pipe, &instance->connecting, &ignored, TRUE);
        }
        CloseHandle(instance->pipe);
    }
    instance->pipe = NULL;
}

/**
 * Counts the pipe's instances once its list is narrowed, after which no process can add one: the listener's own
 * count proves no other process made one while the list still allowed it.
 */
static weivel_standard_wire_outcome only_these_instances(wire_stream_listener *pool, wire_stream_error *error) {
    DWORD instances = 0;
    if (!GetNamedPipeHandleStateW(pool->instances[0].pipe, NULL, &instances, NULL, NULL, NULL, 0)) {
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the pipe's instances could not be counted",
                      GetLastError());
    }
    if (instances != INSTANCE_COUNT) {
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT,
                      "another process made an instance of the pipe while the listener was making its own", 0);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

static int is_closed_pipe(DWORD reason) {
    return reason == ERROR_BROKEN_PIPE || reason == ERROR_PIPE_NOT_CONNECTED || reason == ERROR_NO_DATA ||
           reason == ERROR_OPERATION_ABORTED;
}

/**
 * The pipe at the other end must be owned by this user, as only a listener of this user's makes it: NOT_TRUSTED for an
 * owner that differs, END_OF_STREAM for a pipe its listener closed before the owner was read, BROKEN for an owner that
 * cannot be read otherwise.
 */
static weivel_standard_wire_outcome check_owner(HANDLE pipe, wire_stream_error *error) {
    PSID owner = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    PSID user = current_user();
    weivel_standard_wire_outcome outcome = WEIVEL_STANDARD_WIRE_DONE;
    DWORD reason = user == NULL ? GetLastError()
                                : GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL,
                                                  NULL, NULL, &descriptor);
    if (user == NULL || reason != ERROR_SUCCESS || owner == NULL) {
        outcome = failed(error,
                         is_closed_pipe(reason) ? WEIVEL_STANDARD_WIRE_END_OF_STREAM : WEIVEL_STANDARD_WIRE_BROKEN,
                         "the listener's user cannot be read", reason);
    } else if (!EqualSid(owner, user)) {
        outcome = failed(error, WEIVEL_STANDARD_WIRE_NOT_TRUSTED, "the pipe at the endpoint is not owned by this user",
                         0);
    }
    if (descriptor != NULL) {
        LocalFree(descriptor);
    }
    weivel_standard_memory_release(user);
    return outcome;
}

/**
 * Whose pipe is at `name`, by opening it for nothing but its owner: DONE for this user's, NOT_TRUSTED for another's or
 * for one that keeps this user from even reading the owner, as no listener of this user's does, and otherwise when it
 * cannot be told, as when every instance is taken.
 *
 * @implNote Windows reads a pipe's owner only through a connection, so a listener that is alive accepts one that leaves
 * at once.
 */
static weivel_standard_wire_outcome check_owner_at(const wchar_t *name, wire_stream_error *error) {
    weivel_standard_wire_outcome outcome;
    HANDLE opened = CreateFileW(name, READ_CONTROL, 0, NULL, OPEN_EXISTING,
                                SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (opened == INVALID_HANDLE_VALUE) {
        DWORD reason = GetLastError();
        return failed(error,
                      reason == ERROR_ACCESS_DENIED ? WEIVEL_STANDARD_WIRE_NOT_TRUSTED : WEIVEL_STANDARD_WIRE_BROKEN,
                      "the pipe at the endpoint does not let this user read whose it is", reason);
    }
    outcome = check_owner(opened, error);
    CloseHandle(opened);
    return outcome;
}

/** NOT_TRUSTED when the pipe the system keeps this user from is another's, else NO_ENDPOINT for `reason`. */
static weivel_standard_wire_outcome refuse_occupied(const wchar_t *name, wire_stream_error *error, const char *text,
                                                    DWORD reason) {
    return check_owner_at(name, error) == WEIVEL_STANDARD_WIRE_NOT_TRUSTED
               ? WEIVEL_STANDARD_WIRE_NOT_TRUSTED
               : failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, text, reason);
}

/** Makes every instance, then keeps the list that lets nobody make another or change it. */
static weivel_standard_wire_outcome make_instances(wire_stream_listener *pool, const wchar_t *name,
                                                   pipe_access *access, wire_stream_error *error) {
    size_t at;
    for (at = 0; at < INSTANCE_COUNT; at++) {
        pool->instances[at].connecting.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        pool->instances[at].pipe = make_instance(name, access, at == 0);
        if (pool->instances[at].pipe == INVALID_HANDLE_VALUE || pool->instances[at].connecting.hEvent == NULL) {
            DWORD reason = GetLastError();
            pool->instances[at].pipe = NULL;
            return at == 0 && (reason == ERROR_ACCESS_DENIED || reason == ERROR_PIPE_BUSY)
                       ? refuse_occupied(name, error, "something is already at the endpoint", reason)
                       : failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the pipe could not be made", reason);
        }
    }
    if (SetSecurityInfo(pool->instances[0].pipe, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL,
                        (PACL)access->kept, NULL) != ERROR_SUCCESS) {
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the pipe's security could not be narrowed",
                      GetLastError());
    }
    return only_these_instances(pool, error);
}

static void close_every_instance(wire_stream_listener *pool) {
    size_t at;
    for (at = 0; at < INSTANCE_COUNT; at++) {
        close_instance(&pool->instances[at]);
    }
}

weivel_standard_wire_outcome weivel_standard_wire_stream_listen(const char *endpoint, wire_stream_listener **listener,
                                                                wire_stream_error *error) {
    wire_stream_listener *pool = weivel_standard_memory_allocate_zeroed(1, sizeof *pool);
    pipe_access access;
    wchar_t *name = NULL;
    weivel_standard_wire_outcome outcome;
    memset(&access, 0, sizeof access);
    if (pool == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    InitializeSRWLock(&pool->lock);
    pool->references = 1;
    pool->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    pool->freed_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    outcome = pipe_name_of(endpoint, &name, error);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE &&
        (pool->stop_event == NULL || pool->freed_event == NULL || !describe_access(&access))) {
        outcome = failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the pipe's security could not be made",
                         GetLastError());
    }
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = make_instances(pool, name, &access, error);
    }
    weivel_standard_memory_release(name);
    weivel_standard_memory_release(access.user);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        close_every_instance(pool);
        free_pool(pool);
        return outcome;
    }
    *listener = pool;
    return WEIVEL_STANDARD_WIRE_DONE;
}

static int is_stopped(HANDLE stop_event) {
    return WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0;
}

/** Starts waiting for a client on a free instance; a client already there leaves its event set. */
static void arm_instance(pipe_instance *instance) {
    ResetEvent(instance->connecting.hEvent);
    instance->state = INSTANCE_LISTENING;
    instance->connected_at_once = 0;
    if (ConnectNamedPipe(instance->pipe, &instance->connecting) || GetLastError() == ERROR_PIPE_CONNECTED) {
        instance->connected_at_once = 1;
        SetEvent(instance->connecting.hEvent);
        return;
    }
    if (GetLastError() != ERROR_IO_PENDING) {
        DisconnectNamedPipe(instance->pipe);
        instance->state = INSTANCE_FREE;
    }
}

/** Arms every free instance and gathers what accept waits on: each listening instance, a freed one, and the stop. */
static DWORD gather_waits(wire_stream_listener *pool, HANDLE *waited, size_t *instance_of) {
    DWORD count = 0;
    size_t at;
    AcquireSRWLockExclusive(&pool->lock);
    for (at = 0; at < INSTANCE_COUNT; at++) {
        pipe_instance *instance = &pool->instances[at];
        if (instance->state == INSTANCE_FREE) {
            arm_instance(instance);
        }
        if (instance->state == INSTANCE_LISTENING) {
            waited[count] = instance->connecting.hEvent;
            instance_of[count] = at;
            count++;
        }
    }
    ReleaseSRWLockExclusive(&pool->lock);
    waited[count++] = pool->freed_event;
    waited[count++] = pool->stop_event;
    return count;
}

static weivel_standard_wire_outcome make_stream(HANDLE pipe, wire_stream_listener *pool, size_t instance,
                                                wire_stream **stream, wire_stream_error *error) {
    wire_stream *made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->pipe = pipe;
    made->pool = pool;
    made->instance = instance;
    made->read_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    made->write_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    made->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (made->read_event == NULL || made->write_event == NULL || made->stop_event == NULL) {
        DWORD reason = GetLastError();
        made->pool = NULL;
        made->pipe = NULL;
        weivel_standard_wire_stream_close(made);
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no event could be made", reason);
    }
    *stream = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

/** What NtQueryInformationFile answers for FilePipeLocalInformation, as the Windows driver kit declares it. */
typedef struct pipe_local_information {
    ULONG type;
    ULONG configuration;
    ULONG maximum_instances;
    ULONG current_instances;
    ULONG inbound_quota;
    ULONG read_data_available;
    ULONG outbound_quota;
    ULONG write_quota_available;
    ULONG state;
    ULONG end;
} pipe_local_information;

typedef struct pipe_status_block {
    union {
        LONG status;
        void *pointer;
    } outcome;
    ULONG_PTR information;
} pipe_status_block;

typedef LONG(NTAPI *query_file)(HANDLE, pipe_status_block *, void *, ULONG, int);

#define FILE_PIPE_LOCAL_INFORMATION_CLASS 24
#define FILE_PIPE_CONNECTED_STATE 3

/** Reads the pipe's local information; 0 when the system cannot say. */
static int read_pipe_information(HANDLE pipe, pipe_local_information *information) {
    static query_file query;
    pipe_status_block status;
    if (query == NULL) {
        HMODULE system = GetModuleHandleW(L"ntdll.dll");
        query = system == NULL ? NULL : (query_file)(void (*)(void))GetProcAddress(system, "NtQueryInformationFile");
        if (query == NULL) {
            return 0;
        }
    }
    memset(information, 0, sizeof *information);
    return query(pipe, &status, information, sizeof *information, FILE_PIPE_LOCAL_INFORMATION_CLASS) >= 0;
}

/**
 * 1 while what this end wrote still waits for the other end to read it, and that end is still connected: the
 * outbound quota is only whole again once the other end read everything.
 */
static int other_end_still_reading(HANDLE pipe) {
    pipe_local_information information;
    return read_pipe_information(pipe, &information) && information.state == FILE_PIPE_CONNECTED_STATE &&
           information.write_quota_available < information.outbound_quota;
}

/**
 * Waits, at most WEIVEL_STANDARD_WIRE_DRAIN_DEADLINE, until the other end read what was written or left, since
 * disconnecting an instance discards what its client has not read: polled rather than flushed, because a flush cannot
 * be cancelled and would wait for ever on a peer that stopped reading.
 */
static void let_the_other_end_read(HANDLE pipe) {
    ULONGLONG until = GetTickCount64() + WEIVEL_STANDARD_WIRE_DRAIN_DEADLINE;
    while (other_end_still_reading(pipe) && GetTickCount64() < until) {
        Sleep(1);
    }
}

/** Hands a disconnected instance back to the pool, or ends it when the listener has closed. */
static void hand_back(wire_stream_listener *pool, size_t at) {
    pipe_instance *instance = &pool->instances[at];
    AcquireSRWLockExclusive(&pool->lock);
    instance->ending = ENDING_NONE;
    instance->closed_while_disconnecting = 0;
    if (pool->closed) {
        CloseHandle(instance->pipe);
        instance->pipe = NULL;
    } else {
        instance->state = INSTANCE_FREE;
    }
    ReleaseSRWLockExclusive(&pool->lock);
    SetEvent(pool->freed_event);
    release_pool(pool);
}

static void return_instance(wire_stream_listener *pool, size_t at) {
    pipe_instance *instance = &pool->instances[at];
    let_the_other_end_read(instance->pipe);
    DisconnectNamedPipe(instance->pipe);
    hand_back(pool, at);
}

/**
 * Ends an interrupted instance's traffic as POSIX's shutdown does, once the other end read what was written, and hands
 * it back too when its stream closed meanwhile.
 *
 * @implNote The instance stays CONNECTED, so no accept can take it, until `hand_back`; that runs here only when the
 * close came first, and otherwise on the close, so a disconnect never reaches an instance another client took.
 */
static void disconnect_interrupted(wire_stream_listener *pool, size_t at) {
    pipe_instance *instance = &pool->instances[at];
    int hands_back;
    let_the_other_end_read(instance->pipe);
    DisconnectNamedPipe(instance->pipe);
    AcquireSRWLockExclusive(&pool->lock);
    instance->ending = ENDING_DISCONNECTED;
    hands_back = instance->closed_while_disconnecting;
    ReleaseSRWLockExclusive(&pool->lock);
    if (hands_back) {
        hand_back(pool, at);
    }
}

/** Which instance a drain hands back, for the work item that runs it. */
typedef struct pending_return {
    wire_stream_listener *pool;
    size_t at;
} pending_return;

static void CALLBACK return_when_read(PTP_CALLBACK_INSTANCE callback, void *context) {
    pending_return *pending = context;
    (void)callback;
    return_instance(pending->pool, pending->at);
    weivel_standard_memory_release(pending);
}

static void CALLBACK disconnect_when_read(PTP_CALLBACK_INSTANCE callback, void *context) {
    pending_return *pending = context;
    (void)callback;
    disconnect_interrupted(pending->pool, pending->at);
    weivel_standard_memory_release(pending);
}

/** Runs `disconnect_interrupted` on the system's thread pool: 0 when it could not be queued. */
static int disconnect_later(wire_stream_listener *pool, size_t at) {
    pending_return *pending = weivel_standard_memory_allocate(sizeof *pending);
    if (pending == NULL) {
        return 0;
    }
    pending->pool = pool;
    pending->at = at;
    if (TrySubmitThreadpoolCallback(disconnect_when_read, pending, NULL)) {
        return 1;
    }
    weivel_standard_memory_release(pending);
    return 0;
}

/**
 * Hands an instance back once the other end read what was written, on the system's thread pool, so a close never
 * waits on the other end: one closed on the thread that would read the other end's last frame lets it be read.
 */
static void return_instance_later(wire_stream_listener *pool, size_t at) {
    pending_return *pending = weivel_standard_memory_allocate(sizeof *pending);
    if (pending != NULL) {
        pending->pool = pool;
        pending->at = at;
        if (TrySubmitThreadpoolCallback(return_when_read, pending, NULL)) {
            return;
        }
        weivel_standard_memory_release(pending);
    }
    return_instance(pool, at);
}

/** Takes the instance whose wait ended: a stream when a client connected, nothing when the connect failed. */
static int take_connected(wire_stream_listener *pool, size_t at) {
    pipe_instance *instance = &pool->instances[at];
    DWORD ignored = 0;
    int connected;
    AcquireSRWLockExclusive(&pool->lock);
    connected = instance->connected_at_once ||
                GetOverlappedResult(instance->pipe, &instance->connecting, &ignored, FALSE);
    if (connected) {
        instance->state = INSTANCE_CONNECTED;
        InterlockedIncrement(&pool->references);
    } else {
        DisconnectNamedPipe(instance->pipe);
        instance->state = INSTANCE_FREE;
    }
    ReleaseSRWLockExclusive(&pool->lock);
    return connected;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_accept(wire_stream_listener *listener, wire_stream **stream,
                                                                wire_stream_error *error) {
    HANDLE waited[INSTANCE_COUNT + 2];
    size_t instance_of[INSTANCE_COUNT];
    for (;;) {
        DWORD count;
        DWORD woken;
        if (is_stopped(listener->stop_event)) {
            return failed(error, WEIVEL_STANDARD_WIRE_END_OF_STREAM, "the listener was interrupted", 0);
        }
        count = gather_waits(listener, waited, instance_of);
        woken = WaitForMultipleObjects(count, waited, FALSE, INFINITE);
        if (woken == WAIT_OBJECT_0 + count - 1 || woken == WAIT_FAILED) {
            return woken == WAIT_FAILED ? failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the wait failed", GetLastError())
                                        : failed(error, WEIVEL_STANDARD_WIRE_END_OF_STREAM,
                                                 "the listener was interrupted", 0);
        }
        if (woken < WAIT_OBJECT_0 + count - 2 && take_connected(listener, instance_of[woken - WAIT_OBJECT_0])) {
            size_t at = instance_of[woken - WAIT_OBJECT_0];
            weivel_standard_wire_outcome outcome =
                make_stream(listener->instances[at].pipe, listener, at, stream, error);
            if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
                return_instance(listener, at);
            }
            return outcome;
        }
    }
}

/**
 * 1 when the pipe has fewer instances than a listener keeps for as long as it lives, so what is left are connections a
 * closed listener had accepted; 0 when it has them all or cannot be counted.
 *
 * @implNote Windows calls both busy. Listing the pipes names each one's instances as its size and connects to none. A
 * listener that is just starting has too few for a moment too, so one look does not decide.
 */
static int lacks_a_listener(const wchar_t *name) {
    WIN32_FIND_DATAW listed;
    HANDLE listing = FindFirstFileW(name, &listed);
    if (listing == INVALID_HANDLE_VALUE) {
        return 0;
    }
    FindClose(listing);
    return _wcsicmp(listed.cFileName, name + sizeof LOCAL_PIPE_PREFIX / sizeof LOCAL_PIPE_PREFIX[0] - 1) == 0 &&
           listed.nFileSizeLow < INSTANCE_COUNT;
}

/**
 * The pipe opened, or INVALID_HANDLE_VALUE with `*reason`: ERROR_CANCELLED once `stop` asked, ERROR_FILE_NOT_FOUND also
 * for a busy pipe that lacked a listener on two looks a step apart.
 */
static HANDLE open_pipe(const wchar_t *name, ULONGLONG until, const wire_stream_stop *stop, DWORD *reason) {
    int lacked_one = 0;
    for (;;) {
        HANDLE opened;
        ULONGLONG now;
        int lacks_one;
        if (stop != NULL && stop->asked(stop->context)) {
            *reason = ERROR_CANCELLED;
            return INVALID_HANDLE_VALUE;
        }
        opened = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (opened != INVALID_HANDLE_VALUE) {
            return opened;
        }
        *reason = GetLastError();
        now = GetTickCount64();
        if (*reason != ERROR_PIPE_BUSY || now >= until) {
            return INVALID_HANDLE_VALUE;
        }
        lacks_one = lacks_a_listener(name);
        if (lacks_one && lacked_one) {
            *reason = ERROR_FILE_NOT_FOUND;
            return INVALID_HANDLE_VALUE;
        }
        lacked_one = lacks_one;
        WaitNamedPipeW(name, (DWORD)(until - now < WIRE_STREAM_CONNECT_STEP ? until - now : WIRE_STREAM_CONNECT_STEP));
    }
}

static weivel_standard_wire_outcome refuse_pipe(const wchar_t *name, wire_stream_error *error, DWORD reason) {
    switch (reason) {
    case ERROR_CANCELLED:
        return failed(error, WEIVEL_STANDARD_WIRE_END_OF_STREAM, "the connecting was stopped", 0);
    case ERROR_PIPE_BUSY:
        return failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "the listener took no connection in time", 0);
    case ERROR_ACCESS_DENIED:
        return refuse_occupied(name, error, "the pipe at the endpoint does not let this user in", reason);
    default:
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "nothing listens at the endpoint", reason);
    }
}

/**
 * Opens the pipe and checks its owner, again until `until` when the listener hangs up before the owner is read, as one
 * that holds all the connections it takes does: it is alive, so it is REFUSED at the deadline like a busy one.
 */
static weivel_standard_wire_outcome open_owned_pipe(const wchar_t *name, ULONGLONG until, const wire_stream_stop *stop,
                                                    HANDLE *opened, wire_stream_error *error) {
    for (;;) {
        DWORD reason = 0;
        weivel_standard_wire_outcome outcome;
        *opened = open_pipe(name, until, stop, &reason);
        if (*opened == INVALID_HANDLE_VALUE) {
            return refuse_pipe(name, error, reason);
        }
        if (wire_stream_pause_at != NULL) {
            wire_stream_pause_at(WIRE_STREAM_PAUSE_OPENED);
        }
        outcome = check_owner(*opened, error);
        if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
            return outcome;
        }
        CloseHandle(*opened);
        if (outcome != WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
            return outcome;
        }
        if (GetTickCount64() >= until) {
            return refuse_pipe(name, error, ERROR_PIPE_BUSY);
        }
        Sleep(WIRE_STREAM_HUNG_UP_PAUSE);
    }
}

weivel_standard_wire_outcome weivel_standard_wire_stream_connect(const char *endpoint, uint32_t milliseconds,
                                                                 const wire_stream_stop *stop, wire_stream **stream,
                                                                 wire_stream_error *error) {
    wchar_t *name;
    HANDLE opened;
    weivel_standard_wire_outcome outcome = pipe_name_of(endpoint, &name, error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    outcome = open_owned_pipe(name, GetTickCount64() + milliseconds, stop, &opened, error);
    weivel_standard_memory_release(name);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    outcome = make_stream(opened, NULL, 0, stream, error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        CloseHandle(opened);
    }
    return outcome;
}

/**
 * Waits for an overlapped operation on `handle` for at most `milliseconds`, or for `stop_event`, cancelling the
 * operation when either ends the wait: 1 when it completed, its bytes in `*moved`, 0 when it failed, was stopped or
 * ran out of time, the reason in `*reason` (WAIT_TIMEOUT for the last).
 */
static int await_overlapped(HANDLE handle, OVERLAPPED *overlapped, HANDLE stop_event, DWORD milliseconds,
                            DWORD *moved, DWORD *reason) {
    HANDLE waited[2];
    DWORD woken;
    waited[0] = overlapped->hEvent;
    waited[1] = stop_event;
    woken = WaitForMultipleObjects(2, waited, FALSE, milliseconds);
    if (woken != WAIT_OBJECT_0) {
        CancelIoEx(handle, overlapped);
        GetOverlappedResult(handle, overlapped, moved, TRUE);
        *reason = woken == WAIT_TIMEOUT ? WAIT_TIMEOUT : ERROR_OPERATION_ABORTED;
        return 0;
    }
    if (!GetOverlappedResult(handle, overlapped, moved, FALSE)) {
        *reason = GetLastError();
        return 0;
    }
    return 1;
}

/** One overlapped read or write of at most `length` bytes: 1 with `*moved` bytes moved, 0 with the reason. */
static int move_some(wire_stream *stream, int reading, void *bytes, DWORD length, DWORD milliseconds, DWORD *moved,
                     DWORD *reason) {
    OVERLAPPED overlapped;
    BOOL started;
    memset(&overlapped, 0, sizeof overlapped);
    overlapped.hEvent = reading ? stream->read_event : stream->write_event;
    if (is_stopped(stream->stop_event)) {
        *reason = ERROR_OPERATION_ABORTED;
        return 0;
    }
    started = reading ? ReadFile(stream->pipe, bytes, length, NULL, &overlapped)
                      : WriteFile(stream->pipe, bytes, length, NULL, &overlapped);
    if (!started && GetLastError() != ERROR_IO_PENDING) {
        *reason = GetLastError();
        return 0;
    }
    return await_overlapped(stream->pipe, &overlapped, stream->stop_event, milliseconds, moved, reason);
}

/**
 * Waits until the pipe holds a byte to read, or the other end left, by a read of no bytes.
 *
 * @implNote A pending read counts against the other end's write quota, so a reader blocked in a read of `n` bytes reads
 * to a listener's close as `n` bytes still unread and holds it for the whole WEIVEL_STANDARD_WIRE_DRAIN_DEADLINE; a
 * read of no bytes takes none of the quota.
 */
static int await_readable(wire_stream *stream, DWORD milliseconds, DWORD *reason) {
    char none;
    DWORD available = 0;
    DWORD moved = 0;
    if (PeekNamedPipe(stream->pipe, NULL, 0, NULL, &available, NULL) && available > 0) {
        return 1;
    }
    return move_some(stream, 1, &none, 0, milliseconds, &moved, reason);
}

static DWORD chunk_of(size_t left) {
    return left > (size_t)MAXDWORD ? MAXDWORD : (DWORD)left;
}

/** What is left of a receive's `milliseconds` until `deadline`, so every wait of one receive shares one budget. */
static DWORD time_left(uint32_t milliseconds, ULONGLONG deadline) {
    ULONGLONG now = GetTickCount64();
    if (milliseconds == WIRE_STREAM_FOREVER) {
        return INFINITE;
    }
    return now >= deadline ? 0 : (DWORD)(deadline - now);
}

weivel_standard_wire_outcome weivel_standard_wire_stream_receive(wire_stream *stream, void *bytes, size_t length,
                                                                 size_t *received, uint32_t milliseconds) {
    unsigned char *at = bytes;
    ULONGLONG deadline = GetTickCount64() + milliseconds;
    *received = 0;
    while (*received < length) {
        DWORD moved = 0;
        DWORD reason = 0;
        if (!await_readable(stream, time_left(milliseconds, deadline), &reason) ||
            !move_some(stream, 1, at + *received, chunk_of(length - *received), time_left(milliseconds, deadline),
                       &moved, &reason)) {
            if (reason == WAIT_TIMEOUT) {
                return WIRE_STREAM_TIMED_OUT;
            }
            if (!is_closed_pipe(reason)) {
                return WEIVEL_STANDARD_WIRE_BROKEN;
            }
            return *received == 0 ? WEIVEL_STANDARD_WIRE_END_OF_STREAM : WEIVEL_STANDARD_WIRE_BROKEN;
        }
        if (moved == 0) {
            return *received == 0 ? WEIVEL_STANDARD_WIRE_END_OF_STREAM : WEIVEL_STANDARD_WIRE_BROKEN;
        }
        *received += moved;
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome closed_or_broken(DWORD reason) {
    return is_closed_pipe(reason) ? WEIVEL_STANDARD_WIRE_END_OF_STREAM : WEIVEL_STANDARD_WIRE_BROKEN;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_receive_some(wire_stream *stream, void *bytes, size_t capacity,
                                                                      size_t *received) {
    *received = 0;
    for (;;) {
        DWORD available = 0;
        DWORD moved = 0;
        DWORD reason = 0;
        if (!await_readable(stream, INFINITE, &reason)) {
            return closed_or_broken(reason);
        }
        if (!PeekNamedPipe(stream->pipe, NULL, 0, NULL, &available, NULL)) {
            return closed_or_broken(GetLastError());
        }
        if (available == 0) {
            continue;
        }
        if (!move_some(stream, 1, bytes, available < chunk_of(capacity) ? available : chunk_of(capacity), INFINITE,
                       &moved, &reason)) {
            return closed_or_broken(reason);
        }
        if (moved == 0) {
            return WEIVEL_STANDARD_WIRE_END_OF_STREAM;
        }
        *received = moved;
        return WEIVEL_STANDARD_WIRE_DONE;
    }
}

int weivel_standard_wire_stream_has_arrived(wire_stream *stream) {
    DWORD available = 0;
    return !PeekNamedPipe(stream->pipe, NULL, 0, NULL, &available, NULL) || available > 0;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_send(wire_stream *stream, const void *bytes, size_t length) {
    const unsigned char *at = bytes;
    size_t sent = 0;
    while (sent < length) {
        DWORD moved = 0;
        DWORD reason = 0;
        if (!move_some(stream, 0, (void *)(at + sent), chunk_of(length - sent), INFINITE, &moved, &reason)) {
            return is_closed_pipe(reason) ? WEIVEL_STANDARD_WIRE_END_OF_STREAM : WEIVEL_STANDARD_WIRE_BROKEN;
        }
        sent += moved;
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

/**
 * @implNote A pipe has no write that gives up when it would wait, so this writes no more than the free room the pipe
 * reports, which the system then takes whole: the wait for that overlapped write to finish never waits for the other
 * end to read.
 */
size_t weivel_standard_wire_stream_try_send(wire_stream *stream, const void *bytes, size_t length) {
    pipe_local_information information;
    OVERLAPPED overlapped;
    DWORD part;
    DWORD moved = 0;
    if (is_stopped(stream->stop_event) || !read_pipe_information(stream->pipe, &information) ||
        information.state != FILE_PIPE_CONNECTED_STATE || information.write_quota_available == 0) {
        return 0;
    }
    part = chunk_of(length) < information.write_quota_available ? chunk_of(length) : information.write_quota_available;
    memset(&overlapped, 0, sizeof overlapped);
    overlapped.hEvent = stream->write_event;
    if (!WriteFile(stream->pipe, bytes, part, NULL, &overlapped) && GetLastError() != ERROR_IO_PENDING) {
        return 0;
    }
    if (!GetOverlappedResult(stream->pipe, &overlapped, &moved, TRUE)) {
        return 0;
    }
    return moved;
}

/**
 * Stops every wait on the stream and, for an accepted instance, disconnects it once the other end read what was
 * written, so the other end hears the end at once rather than at the close. A client's handle has no such half close,
 * and stays open until the close.
 */
void weivel_standard_wire_stream_interrupt(wire_stream *stream) {
    pipe_instance *instance;
    int disconnects = 0;
    SetEvent(stream->stop_event);
    if (stream->pool == NULL) {
        return;
    }
    instance = &stream->pool->instances[stream->instance];
    AcquireSRWLockExclusive(&stream->pool->lock);
    if (instance->ending == ENDING_NONE) {
        instance->ending = ENDING_DISCONNECTING;
        disconnects = 1;
    }
    ReleaseSRWLockExclusive(&stream->pool->lock);
    if (disconnects && !disconnect_later(stream->pool, stream->instance)) {
        AcquireSRWLockExclusive(&stream->pool->lock);
        instance->ending = ENDING_NONE;
        ReleaseSRWLockExclusive(&stream->pool->lock);
    }
}

/** Hands a closed stream's instance back, through whatever its interrupt began. */
static void close_instance_of(wire_stream *stream) {
    pipe_instance *instance = &stream->pool->instances[stream->instance];
    instance_ending ending;
    AcquireSRWLockExclusive(&stream->pool->lock);
    ending = instance->ending;
    instance->closed_while_disconnecting = ending == ENDING_DISCONNECTING;
    ReleaseSRWLockExclusive(&stream->pool->lock);
    if (ending == ENDING_DISCONNECTED) {
        hand_back(stream->pool, stream->instance);
    } else if (ending == ENDING_NONE) {
        return_instance_later(stream->pool, stream->instance);
    }
}

void weivel_standard_wire_stream_close(wire_stream *stream) {
    if (stream == NULL) {
        return;
    }
    if (stream->pool != NULL) {
        close_instance_of(stream);
    } else if (stream->pipe != NULL && stream->pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(stream->pipe);
    }
    if (stream->read_event != NULL) {
        CloseHandle(stream->read_event);
    }
    if (stream->write_event != NULL) {
        CloseHandle(stream->write_event);
    }
    if (stream->stop_event != NULL) {
        CloseHandle(stream->stop_event);
    }
    weivel_standard_memory_release(stream);
}

void weivel_standard_wire_stream_listener_interrupt(wire_stream_listener *listener) {
    SetEvent(listener->stop_event);
}

void weivel_standard_wire_stream_listener_close(wire_stream_listener *listener) {
    size_t at;
    if (listener == NULL) {
        return;
    }
    AcquireSRWLockExclusive(&listener->lock);
    listener->closed = 1;
    for (at = 0; at < INSTANCE_COUNT; at++) {
        if (listener->instances[at].state != INSTANCE_CONNECTED) {
            close_instance(&listener->instances[at]);
        }
    }
    ReleaseSRWLockExclusive(&listener->lock);
    release_pool(listener);
}

uint64_t weivel_standard_wire_stream_now(void) {
    return (uint64_t)GetTickCount64();
}

int weivel_standard_wire_stream_random(void *bytes, size_t length) {
    return length <= 0xFFFFFFFFu &&
           BCRYPT_SUCCESS(BCryptGenRandom(NULL, bytes, (ULONG)length, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}
