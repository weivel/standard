#if defined(__linux__)
/** Linux names the peer's credentials, SO_PEERCRED and struct ucred, only under _GNU_SOURCE. */
#define _GNU_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__)
/** Apple's headers hide getpeereid and SO_NOSIGPIPE under a strict _POSIX_C_SOURCE unless this is defined too. */
#define _DARWIN_C_SOURCE
#endif

#include "wire_stream.h"

#include "allocation.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#define BACKLOG 16

struct wire_stream {
    int socket;
};

struct wire_stream_listener {
    int socket;
    int wake_read;
    int wake_write;
    char *path;
};

static weivel_standard_wire_outcome failed(wire_stream_error *error, weivel_standard_wire_outcome outcome,
                                           const char *reason, long code) {
    error->reason = reason;
    error->code = code;
    return outcome;
}

static void keep_from_children(int descriptor) {
    int flags = fcntl(descriptor, F_GETFD);
    if (flags >= 0) {
        fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC);
    }
}

static weivel_standard_wire_outcome address_of(const char *endpoint, struct sockaddr_un *address,
                                               wire_stream_error *error) {
    size_t length = strlen(endpoint);
    memset(address, 0, sizeof *address);
    address->sun_family = AF_UNIX;
    if (length == 0 || length >= sizeof address->sun_path) {
        return failed(error, WEIVEL_STANDARD_WIRE_MALFORMED, "the endpoint is empty or longer than a socket path holds",
                      0);
    }
    memcpy(address->sun_path, endpoint, length + 1);
    return WEIVEL_STANDARD_WIRE_DONE;
}

/** The directory holding the endpoint must be a real directory of this user's, open to no one else. */
static weivel_standard_wire_outcome check_directory(const char *endpoint, wire_stream_error *error) {
    const char *slash = strrchr(endpoint, '/');
    size_t length = slash == NULL ? 1 : (slash == endpoint ? 1 : (size_t)(slash - endpoint));
    char *directory = weivel_standard_memory_allocate(length + 1);
    struct stat status;
    int looked;
    if (directory == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    memcpy(directory, slash == NULL ? "." : endpoint, length);
    directory[length] = '\0';
    looked = lstat(directory, &status);
    weivel_standard_memory_release(directory);
    if (looked != 0) {
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the endpoint's directory cannot be looked at", errno);
    }
    if (!S_ISDIR(status.st_mode) || status.st_uid != geteuid() || (status.st_mode & 077) != 0) {
        return failed(error, WEIVEL_STANDARD_WIRE_REFUSED,
                      "the endpoint's directory is not a directory of this user's alone (mode 0700, not a link)", 0);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

static int peer_is_this_user(int socket) {
#if defined(__linux__)
    struct ucred credentials;
    socklen_t length = sizeof credentials;
    return getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &credentials, &length) == 0 &&
           credentials.uid == geteuid();
#else
    uid_t user;
    gid_t group;
    return getpeereid(socket, &user, &group) == 0 && user == geteuid();
#endif
}

static int open_socket(void) {
    int made = socket(AF_UNIX, SOCK_STREAM, 0);
    if (made >= 0) {
        keep_from_children(made);
#if defined(SO_NOSIGPIPE)
        {
            int on = 1;
            setsockopt(made, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
        }
#endif
    }
    return made;
}

static weivel_standard_wire_outcome make_wake_pipe(wire_stream_listener *listener, wire_stream_error *error) {
    int ends[2];
    if (pipe(ends) != 0) {
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no pipe could be made to interrupt accept with", errno);
    }
    keep_from_children(ends[0]);
    keep_from_children(ends[1]);
    listener->wake_read = ends[0];
    listener->wake_write = ends[1];
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome bind_private(wire_stream_listener *listener, const struct sockaddr_un *address,
                                                 wire_stream_error *error) {
    if (bind(listener->socket, (const struct sockaddr *)address, sizeof *address) != 0) {
        return errno == EADDRINUSE ? failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "something is already at the endpoint",
                                            0)
                                   : failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the socket could not be bound", errno);
    }
    if (chmod(address->sun_path, S_IRUSR | S_IWUSR) != 0) {
        int reason = errno;
        unlink(address->sun_path);
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the socket could not be made the user's alone", reason);
    }
    if (listen(listener->socket, BACKLOG) != 0) {
        int reason = errno;
        unlink(address->sun_path);
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the socket could not listen", reason);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

static void close_listener_parts(wire_stream_listener *listener) {
    if (listener->socket >= 0) {
        close(listener->socket);
    }
    if (listener->wake_read >= 0) {
        close(listener->wake_read);
    }
    if (listener->wake_write >= 0) {
        close(listener->wake_write);
    }
    weivel_standard_memory_release(listener->path);
    weivel_standard_memory_release(listener);
}

weivel_standard_wire_outcome weivel_standard_wire_stream_listen(const char *endpoint, wire_stream_listener **listener,
                                                                wire_stream_error *error) {
    struct sockaddr_un address;
    wire_stream_listener *made;
    size_t length = strlen(endpoint);
    weivel_standard_wire_outcome outcome = address_of(endpoint, &address, error);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = check_directory(endpoint, error);
    }
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->wake_read = -1;
    made->wake_write = -1;
    made->path = weivel_standard_memory_allocate(length + 1);
    made->socket = open_socket();
    if (made->path == NULL) {
        close_listener_parts(made);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    memcpy(made->path, endpoint, length + 1);
    outcome = made->socket < 0 ? failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no socket could be made", errno)
                               : make_wake_pipe(made, error);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = bind_private(made, &address, error);
    }
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        close_listener_parts(made);
        return outcome;
    }
    *listener = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome make_stream(int socket, wire_stream **stream) {
    wire_stream *made = weivel_standard_memory_allocate(sizeof *made);
    if (made == NULL) {
        close(socket);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->socket = socket;
    *stream = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

/** Waits until a connection is waiting or the listener is interrupted: 1 for a connection. */
static int wait_for_connection(wire_stream_listener *listener) {
    struct pollfd watched[2];
    watched[0].fd = listener->socket;
    watched[0].events = POLLIN;
    watched[1].fd = listener->wake_read;
    watched[1].events = POLLIN;
    for (;;) {
        watched[0].revents = 0;
        watched[1].revents = 0;
        if (poll(watched, 2, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 0;
        }
        if (watched[1].revents != 0) {
            return 0;
        }
        if (watched[0].revents != 0) {
            return 1;
        }
    }
}

weivel_standard_wire_outcome weivel_standard_wire_stream_accept(wire_stream_listener *listener, wire_stream **stream,
                                                                wire_stream_error *error) {
    for (;;) {
        int accepted;
        if (!wait_for_connection(listener)) {
            return failed(error, WEIVEL_STANDARD_WIRE_END_OF_STREAM, "the listener was interrupted", 0);
        }
        accepted = accept(listener->socket, NULL, NULL);
        if (accepted < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == ECONNABORTED) {
                continue;
            }
            return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no connection could be accepted", errno);
        }
        keep_from_children(accepted);
        if (!peer_is_this_user(accepted)) {
            close(accepted);
            return failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "a process of another user connected", 0);
        }
        return make_stream(accepted, stream);
    }
}

/** The socket at the endpoint must be one this user made. */
static weivel_standard_wire_outcome check_socket(const char *endpoint, wire_stream_error *error) {
    struct stat status;
    if (lstat(endpoint, &status) != 0) {
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "nothing listens at the endpoint", errno);
    }
    if (!S_ISSOCK(status.st_mode) || status.st_uid != geteuid()) {
        return failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "the endpoint is not a socket of this user's", 0);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_connect(const char *endpoint, wire_stream **stream,
                                                                 wire_stream_error *error) {
    struct sockaddr_un address;
    int made;
    weivel_standard_wire_outcome outcome = address_of(endpoint, &address, error);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = check_directory(endpoint, error);
    }
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = check_socket(endpoint, error);
    }
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    made = open_socket();
    if (made < 0) {
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no socket could be made", errno);
    }
    while (connect(made, (const struct sockaddr *)&address, sizeof address) != 0) {
        int reason = errno;
        if (reason == EINTR) {
            continue;
        }
        close(made);
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "nothing listens at the endpoint", reason);
    }
    if (!peer_is_this_user(made)) {
        close(made);
        return failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "a process of another user listens at the endpoint", 0);
    }
    return make_stream(made, stream);
}

weivel_standard_wire_outcome weivel_standard_wire_stream_receive(wire_stream *stream, void *bytes, size_t length,
                                                                 size_t *received) {
    unsigned char *at = bytes;
    *received = 0;
    while (*received < length) {
        ssize_t got = recv(stream->socket, at + *received, length - *received, 0);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            if (got < 0 && errno != ECONNRESET && errno != ENOTCONN) {
                return WEIVEL_STANDARD_WIRE_BROKEN;
            }
            return *received == 0 ? WEIVEL_STANDARD_WIRE_END_OF_STREAM : WEIVEL_STANDARD_WIRE_BROKEN;
        }
        *received += (size_t)got;
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_send(wire_stream *stream, const void *bytes, size_t length) {
    const unsigned char *at = bytes;
    size_t sent = 0;
#if defined(MSG_NOSIGNAL)
    int flags = MSG_NOSIGNAL;
#else
    int flags = 0;
#endif
    while (sent < length) {
        ssize_t put = send(stream->socket, at + sent, length - sent, flags);
        if (put < 0 && errno == EINTR) {
            continue;
        }
        if (put <= 0) {
            return errno == EPIPE || errno == ECONNRESET || errno == ENOTCONN ? WEIVEL_STANDARD_WIRE_END_OF_STREAM
                                                                               : WEIVEL_STANDARD_WIRE_BROKEN;
        }
        sent += (size_t)put;
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

void weivel_standard_wire_stream_interrupt(wire_stream *stream) {
    shutdown(stream->socket, SHUT_RDWR);
}

void weivel_standard_wire_stream_close(wire_stream *stream) {
    if (stream != NULL) {
        close(stream->socket);
        weivel_standard_memory_release(stream);
    }
}

void weivel_standard_wire_stream_listener_interrupt(wire_stream_listener *listener) {
    unsigned char wake = 1;
    ssize_t written;
    do {
        written = write(listener->wake_write, &wake, 1);
    } while (written < 0 && errno == EINTR);
}

void weivel_standard_wire_stream_listener_close(wire_stream_listener *listener) {
    if (listener != NULL) {
        unlink(listener->path);
        close_listener_parts(listener);
    }
}
