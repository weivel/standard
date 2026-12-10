#include "wire_stream.h"

#include "allocation.h"

#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#define PIPE_BUFFER_SIZE (64 * 1024)
#define BUSY_ATTEMPTS 20
#define BUSY_WAIT_MILLISECONDS 500
#define LONGEST_ENDPOINT 256

static const wchar_t LOCAL_PIPE_PREFIX[] = L"\\\\.\\pipe\\";

/** One handle with its own event per direction and one that interrupts every wait on it. */
struct wire_stream {
    HANDLE pipe;
    HANDLE read_event;
    HANDLE write_event;
    HANDLE stop_event;
};

struct wire_stream_listener {
    wchar_t *name;
    HANDLE pending;
    HANDLE stop_event;
    PSID user;
    SECURITY_DESCRIPTOR descriptor;
    PACL access;
};

static weivel_standard_wire_outcome failed(wire_stream_error *error, weivel_standard_wire_outcome outcome,
                                           const char *reason, DWORD code) {
    error->reason = reason;
    error->code = (long)code;
    return outcome;
}

/** The endpoint as UTF-16; 0 when it is not a local pipe name, which keeps every remote pipe out. */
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

/** A descriptor owned by the user and granting the user alone everything, so no other account opens the pipe. */
static int describe_user_only(wire_stream_listener *listener) {
    DWORD length = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + GetLengthSid(listener->user) - sizeof(DWORD);
    listener->access = weivel_standard_memory_allocate(length);
    return listener->access != NULL && InitializeAcl(listener->access, length, ACL_REVISION) &&
           AddAccessAllowedAce(listener->access, ACL_REVISION, GENERIC_ALL, listener->user) &&
           InitializeSecurityDescriptor(&listener->descriptor, SECURITY_DESCRIPTOR_REVISION) &&
           SetSecurityDescriptorOwner(&listener->descriptor, listener->user, FALSE) &&
           SetSecurityDescriptorDacl(&listener->descriptor, TRUE, listener->access, FALSE);
}

static HANDLE make_instance(wire_stream_listener *listener, int first) {
    SECURITY_ATTRIBUTES attributes;
    DWORD open_mode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0);
    attributes.nLength = sizeof attributes;
    attributes.lpSecurityDescriptor = &listener->descriptor;
    attributes.bInheritHandle = FALSE;
    return CreateNamedPipeW(listener->name, open_mode,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                            PIPE_UNLIMITED_INSTANCES, PIPE_BUFFER_SIZE, PIPE_BUFFER_SIZE, 0, &attributes);
}

static void close_listener_parts(wire_stream_listener *listener) {
    if (listener->pending != NULL && listener->pending != INVALID_HANDLE_VALUE) {
        CloseHandle(listener->pending);
    }
    if (listener->stop_event != NULL) {
        CloseHandle(listener->stop_event);
    }
    weivel_standard_memory_release(listener->name);
    weivel_standard_memory_release(listener->user);
    weivel_standard_memory_release(listener->access);
    weivel_standard_memory_release(listener);
}

weivel_standard_wire_outcome weivel_standard_wire_stream_listen(const char *endpoint, wire_stream_listener **listener,
                                                                wire_stream_error *error) {
    wire_stream_listener *made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    weivel_standard_wire_outcome outcome;
    DWORD reason;
    if (made == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    outcome = pipe_name_of(endpoint, &made->name, error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        close_listener_parts(made);
        return outcome;
    }
    made->user = current_user();
    made->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (made->user == NULL || made->stop_event == NULL || !describe_user_only(made)) {
        reason = GetLastError();
        close_listener_parts(made);
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the pipe's security could not be made", reason);
    }
    made->pending = make_instance(made, 1);
    if (made->pending == INVALID_HANDLE_VALUE) {
        reason = GetLastError();
        close_listener_parts(made);
        return reason == ERROR_ACCESS_DENIED || reason == ERROR_PIPE_BUSY
                   ? failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "something is already at the endpoint", reason)
                   : failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the pipe could not be made", reason);
    }
    *listener = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

/**
 * Waits for an overlapped operation on `handle` or for `stop_event`, cancelling the operation when stopped: 1 when it
 * completed, its bytes in `*transferred`, 0 when it failed or was stopped, the reason in `*reason`.
 */
static int await_overlapped(HANDLE handle, OVERLAPPED *overlapped, HANDLE stop_event, DWORD *transferred,
                            DWORD *reason) {
    HANDLE waited[2];
    waited[0] = overlapped->hEvent;
    waited[1] = stop_event;
    if (WaitForMultipleObjects(2, waited, FALSE, INFINITE) != WAIT_OBJECT_0) {
        CancelIoEx(handle, overlapped);
        GetOverlappedResult(handle, overlapped, transferred, TRUE);
        *reason = ERROR_OPERATION_ABORTED;
        return 0;
    }
    if (!GetOverlappedResult(handle, overlapped, transferred, FALSE)) {
        *reason = GetLastError();
        return 0;
    }
    return 1;
}

static int is_stopped(HANDLE stop_event) {
    return WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0;
}

static weivel_standard_wire_outcome wait_for_client(wire_stream_listener *listener, wire_stream_error *error) {
    OVERLAPPED overlapped;
    DWORD transferred = 0;
    DWORD reason = 0;
    memset(&overlapped, 0, sizeof overlapped);
    overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (overlapped.hEvent == NULL) {
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no event could be made", GetLastError());
    }
    if (!ConnectNamedPipe(listener->pending, &overlapped)) {
        reason = GetLastError();
        if (reason == ERROR_IO_PENDING) {
            reason = await_overlapped(listener->pending, &overlapped, listener->stop_event, &transferred, &reason)
                         ? ERROR_PIPE_CONNECTED
                         : reason;
        }
    } else {
        reason = ERROR_PIPE_CONNECTED;
    }
    CloseHandle(overlapped.hEvent);
    if (is_stopped(listener->stop_event)) {
        return failed(error, WEIVEL_STANDARD_WIRE_END_OF_STREAM, "the listener was interrupted", 0);
    }
    if (reason != ERROR_PIPE_CONNECTED && reason != ERROR_NO_DATA) {
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no client could be accepted", reason);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome make_stream(HANDLE pipe, wire_stream **stream, wire_stream_error *error) {
    wire_stream *made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        CloseHandle(pipe);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->pipe = pipe;
    made->read_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    made->write_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    made->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (made->read_event == NULL || made->write_event == NULL || made->stop_event == NULL) {
        DWORD reason = GetLastError();
        weivel_standard_wire_stream_close(made);
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no event could be made", reason);
    }
    *stream = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_accept(wire_stream_listener *listener, wire_stream **stream,
                                                                wire_stream_error *error) {
    weivel_standard_wire_outcome outcome;
    HANDLE connected;
    if (is_stopped(listener->stop_event)) {
        return failed(error, WEIVEL_STANDARD_WIRE_END_OF_STREAM, "the listener was interrupted", 0);
    }
    if (listener->pending == INVALID_HANDLE_VALUE) {
        listener->pending = make_instance(listener, 0);
        if (listener->pending == INVALID_HANDLE_VALUE) {
            return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the pipe could not be made", GetLastError());
        }
    }
    outcome = wait_for_client(listener, error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    connected = listener->pending;
    listener->pending = make_instance(listener, 0);
    return make_stream(connected, stream, error);
}

/** The pipe at the other end must be owned by this user, as only a listener of this user's makes it. */
static int pipe_is_this_users(HANDLE pipe) {
    PSID owner = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    PSID user = current_user();
    int same = 0;
    if (user != NULL && GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL,
                                        &descriptor) == ERROR_SUCCESS) {
        same = owner != NULL && EqualSid(owner, user);
    }
    if (descriptor != NULL) {
        LocalFree(descriptor);
    }
    weivel_standard_memory_release(user);
    return same;
}

static HANDLE open_pipe(const wchar_t *name, DWORD *reason) {
    int attempt;
    for (attempt = 0; attempt < BUSY_ATTEMPTS; attempt++) {
        HANDLE opened = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                                    FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (opened != INVALID_HANDLE_VALUE) {
            return opened;
        }
        *reason = GetLastError();
        if (*reason != ERROR_PIPE_BUSY) {
            return INVALID_HANDLE_VALUE;
        }
        WaitNamedPipeW(name, BUSY_WAIT_MILLISECONDS);
    }
    return INVALID_HANDLE_VALUE;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_connect(const char *endpoint, wire_stream **stream,
                                                                 wire_stream_error *error) {
    wchar_t *name;
    HANDLE opened;
    DWORD reason = 0;
    weivel_standard_wire_outcome outcome = pipe_name_of(endpoint, &name, error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    opened = open_pipe(name, &reason);
    weivel_standard_memory_release(name);
    if (opened == INVALID_HANDLE_VALUE) {
        return reason == ERROR_ACCESS_DENIED
                   ? failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "the pipe at the endpoint is not this user's", reason)
                   : failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "nothing listens at the endpoint", reason);
    }
    if (!pipe_is_this_users(opened)) {
        CloseHandle(opened);
        return failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "the pipe at the endpoint is not owned by this user", 0);
    }
    return make_stream(opened, stream, error);
}

static int is_closed_pipe(DWORD reason) {
    return reason == ERROR_BROKEN_PIPE || reason == ERROR_PIPE_NOT_CONNECTED || reason == ERROR_NO_DATA ||
           reason == ERROR_OPERATION_ABORTED;
}

/** One overlapped read or write of at most `length` bytes: 1 with `*moved` bytes moved, 0 with the reason. */
static int move_some(wire_stream *stream, int reading, void *bytes, DWORD length, DWORD *moved, DWORD *reason) {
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
    return await_overlapped(stream->pipe, &overlapped, stream->stop_event, moved, reason);
}

static DWORD chunk_of(size_t left) {
    return left > (size_t)MAXDWORD ? MAXDWORD : (DWORD)left;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_receive(wire_stream *stream, void *bytes, size_t length,
                                                                 size_t *received) {
    unsigned char *at = bytes;
    *received = 0;
    while (*received < length) {
        DWORD moved = 0;
        DWORD reason = 0;
        if (!move_some(stream, 1, at + *received, chunk_of(length - *received), &moved, &reason)) {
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

weivel_standard_wire_outcome weivel_standard_wire_stream_send(wire_stream *stream, const void *bytes, size_t length) {
    const unsigned char *at = bytes;
    size_t sent = 0;
    while (sent < length) {
        DWORD moved = 0;
        DWORD reason = 0;
        if (!move_some(stream, 0, (void *)(at + sent), chunk_of(length - sent), &moved, &reason)) {
            return is_closed_pipe(reason) ? WEIVEL_STANDARD_WIRE_END_OF_STREAM : WEIVEL_STANDARD_WIRE_BROKEN;
        }
        sent += moved;
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

void weivel_standard_wire_stream_interrupt(wire_stream *stream) {
    SetEvent(stream->stop_event);
}

void weivel_standard_wire_stream_close(wire_stream *stream) {
    if (stream == NULL) {
        return;
    }
    if (stream->pipe != NULL && stream->pipe != INVALID_HANDLE_VALUE) {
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
    if (listener != NULL) {
        close_listener_parts(listener);
    }
}
