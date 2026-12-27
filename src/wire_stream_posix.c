#if defined(__linux__)
/** Linux names SO_PEERCRED, struct ucred, accept4 and pipe2 only under _GNU_SOURCE. */
#define _GNU_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__)
/** Apple's headers hide getpeereid, SO_NOSIGPIPE and arc4random_buf under a strict _POSIX_C_SOURCE otherwise. */
#define _DARWIN_C_SOURCE
#endif

#include "wire_stream.h"

#include "allocation.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/random.h>
#endif

#define BACKLOG 16
#define LOCK_SUFFIX ".lock"
#define LOCK_ATTEMPTS 8

struct wire_stream {
    int socket;
};

struct wire_stream_listener {
    int socket;
    int wake_read;
    int wake_write;
    int lock;
    char *path;
    char *lock_path;
};

static weivel_standard_wire_outcome failed(wire_stream_error *error, weivel_standard_wire_outcome outcome,
                                           const char *reason, long code) {
    error->reason = reason;
    error->code = code;
    return outcome;
}

/**
 * @implNote Where the system cannot make a descriptor close-on-exec as it is born (macOS has no SOCK_CLOEXEC,
 * accept4 or pipe2), it is marked at once after, and a fork on another thread in between could still inherit it.
 */
static void keep_from_children(int descriptor) {
    int flags = fcntl(descriptor, F_GETFD);
    if (flags >= 0 && (flags & FD_CLOEXEC) == 0) {
        fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC);
    }
}

/** On systems without MSG_NOSIGNAL, a write to a closed peer must not raise SIGPIPE in the host. */
static void quiet_broken_pipe(int descriptor) {
#if defined(SO_NOSIGPIPE)
    int on = 1;
    setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#else
    (void)descriptor;
#endif
}

/**
 * @implNote macOS gives a Unix stream socket 8 KiB send and receive buffers by default (`net.local.stream.sendspace`
 * and `recvspace`), so a 1 MiB frame took 3.1 to 3.6 ms on CI against 0.13 to 0.29 ms on Linux and Windows; other
 * systems keep their own defaults. A refused size leaves the default, which is slower and still correct.
 */
static void widen_buffers(int descriptor) {
#if defined(__APPLE__)
    int size = 256 * 1024;
    setsockopt(descriptor, SOL_SOCKET, SO_SNDBUF, &size, sizeof size);
    setsockopt(descriptor, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
#else
    (void)descriptor;
#endif
}

static int open_socket(void) {
#if defined(SOCK_CLOEXEC)
    int made = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
    int made = socket(AF_UNIX, SOCK_STREAM, 0);
#endif
    if (made >= 0) {
        keep_from_children(made);
        quiet_broken_pipe(made);
        widen_buffers(made);
    }
    return made;
}

static int accept_connection(int listening) {
#if defined(__linux__)
    int accepted = accept4(listening, NULL, NULL, SOCK_CLOEXEC);
#else
    int accepted = accept(listening, NULL, NULL);
#endif
    if (accepted >= 0) {
        keep_from_children(accepted);
        quiet_broken_pipe(accepted);
        widen_buffers(accepted);
    }
    return accepted;
}

static int open_pipe(int ends[2]) {
#if defined(__linux__)
    if (pipe2(ends, O_CLOEXEC) != 0) {
        return 0;
    }
#else
    if (pipe(ends) != 0) {
        return 0;
    }
#endif
    keep_from_children(ends[0]);
    keep_from_children(ends[1]);
    return 1;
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
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the endpoint's directory cannot be looked at", errno);
    }
    if (!S_ISDIR(status.st_mode) || status.st_uid != geteuid() || (status.st_mode & 077) != 0) {
        return failed(error, WEIVEL_STANDARD_WIRE_NOT_TRUSTED,
                      "the endpoint's directory is not a directory of this user's alone (mode 0700, not a link)", 0);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

/** Reads the user of the process at the other end; 0 when the system does not say, as for one that has gone. */
static int read_peer_user(int socket, uid_t *user) {
#if defined(__linux__)
    struct ucred credentials;
    socklen_t length = sizeof credentials;
    if (getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0) {
        return 0;
    }
    *user = credentials.uid;
    return 1;
#else
    gid_t group;
    return getpeereid(socket, user, &group) == 0;
#endif
}

static weivel_standard_wire_outcome make_wake_pipe(wire_stream_listener *listener, wire_stream_error *error) {
    int ends[2];
    if (!open_pipe(ends)) {
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "no pipe could be made to interrupt accept with", errno);
    }
    listener->wake_read = ends[0];
    listener->wake_write = ends[1];
    return WEIVEL_STANDARD_WIRE_DONE;
}

/** 1 for the error O_NOFOLLOW answers a link with: ELOOP, EMLINK on some BSDs, EFTYPE on others. */
static int is_link_refusal(int reason) {
#if defined(EFTYPE)
    if (reason == EFTYPE) {
        return 1;
    }
#endif
    return reason == ELOOP || reason == EMLINK;
}

/**
 * Sets the sticky bit, which the XDG runtime directory's cleanup honours by leaving the file in place.
 *
 * @implNote macOS refuses the bit on a file to anyone but root (EFTYPE), so there the file goes without it.
 */
static void keep_from_cleanup(int descriptor) {
    fchmod(descriptor, S_ISVTX | S_IRUSR | S_IWUSR);
}

/** Opens the lock file beside the socket, refusing anything there but a regular file of this user's alone, one name. */
static weivel_standard_wire_outcome open_lock_file(const char *lock_path, int *opened, wire_stream_error *error) {
    struct stat status;
    int made = open(lock_path, O_RDONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, S_IRUSR | S_IWUSR);
    if (made < 0) {
        return is_link_refusal(errno)
                   ? failed(error, WEIVEL_STANDARD_WIRE_NOT_TRUSTED, "the endpoint's lock file is a link", 0)
                   : failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the endpoint's lock file cannot be opened",
                            errno);
    }
    if (fstat(made, &status) != 0) {
        int reason = errno;
        close(made);
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the endpoint's lock file cannot be looked at", reason);
    }
    if (!S_ISREG(status.st_mode) || status.st_uid != geteuid() ||
        (status.st_mode & 077) != 0 || status.st_nlink != 1) {
        close(made);
        return failed(error, WEIVEL_STANDARD_WIRE_NOT_TRUSTED,
                      "the endpoint's lock file is not a file of this user's alone (mode 0600, one name)", 0);
    }
    keep_from_cleanup(made);
    *opened = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

static int is_at_path(int descriptor, const char *path) {
    struct stat held;
    struct stat named;
    return fstat(descriptor, &held) == 0 && lstat(path, &named) == 0 && held.st_dev == named.st_dev &&
           held.st_ino == named.st_ino;
}

/**
 * Takes the endpoint's lock, held for the listener's life and released by the system when its process dies: REFUSED at
 * once when a listener that is alive holds it.
 *
 * @implNote flock rather than fcntl's locks: those belong to the process, so a second listen in the same process would
 * take them again and the first close of any descriptor of the file would drop them. A lock taken on a file its holder
 * unlinked as it closed guards nothing, so the lock counts only while the file it is on is still the one at the path.
 */
static weivel_standard_wire_outcome take_lock(wire_stream_listener *listener, wire_stream_error *error) {
    int attempt;
    for (attempt = 0; attempt < LOCK_ATTEMPTS; attempt++) {
        int opened = -1;
        weivel_standard_wire_outcome outcome = open_lock_file(listener->lock_path, &opened, error);
        if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
            return outcome;
        }
        if (flock(opened, LOCK_EX | LOCK_NB) != 0) {
            int reason = errno;
            close(opened);
            return reason == EWOULDBLOCK
                       ? failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT,
                                "a listener that is alive holds the endpoint", 0)
                       : failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the endpoint's lock could not be taken",
                                reason);
        }
        if (is_at_path(opened, listener->lock_path)) {
            listener->lock = opened;
            return WEIVEL_STANDARD_WIRE_DONE;
        }
        close(opened);
    }
    return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the endpoint's lock file kept being replaced", 0);
}

/**
 * 1 while the listener's lock is still on the file at the lock path. When something outside the listeners removed or
 * replaced that file, another listener may hold the endpoint now, and its socket and lock file are not this one's.
 */
static int still_holds_endpoint(const wire_stream_listener *listener) {
    return listener->lock >= 0 && is_at_path(listener->lock, listener->lock_path);
}

/**
 * Lets the lock go, unlinking its file first: only the holder unlinks it, and only after the socket is gone, so a
 * listener that opened the file before the unlink finds the file no longer at the path and opens the new one.
 */
static void release_lock(wire_stream_listener *listener) {
    if (listener->lock >= 0) {
        if (still_holds_endpoint(listener)) {
            unlink(listener->lock_path);
        }
        close(listener->lock);
    }
}

/** 1 when the path holds a socket of this user's, which with the endpoint's lock held a listener that died left. */
static int is_left_socket(const char *path) {
    struct stat status;
    return lstat(path, &status) == 0 && S_ISSOCK(status.st_mode) && status.st_uid == geteuid();
}

static int bind_socket(int socket, const struct sockaddr_un *address) {
    if (bind(socket, (const struct sockaddr *)address, sizeof *address) == 0) {
        return 1;
    }
    if (errno != EADDRINUSE || !is_left_socket(address->sun_path) || unlink(address->sun_path) != 0) {
        errno = EADDRINUSE;
        return 0;
    }
    return bind(socket, (const struct sockaddr *)address, sizeof *address) == 0;
}

static weivel_standard_wire_outcome refuse_occupied(const char *path, wire_stream_error *error) {
    struct stat status;
    return lstat(path, &status) == 0 && status.st_uid != geteuid()
               ? failed(error, WEIVEL_STANDARD_WIRE_NOT_TRUSTED, "what is at the endpoint is another user's", 0)
               : failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "something that is no socket is at the endpoint", 0);
}

static weivel_standard_wire_outcome bind_private(wire_stream_listener *listener, const struct sockaddr_un *address,
                                                 wire_stream_error *error) {
    if (!bind_socket(listener->socket, address)) {
        return errno == EADDRINUSE
                   ? refuse_occupied(address->sun_path, error)
                   : failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the socket could not be bound", errno);
    }
    if (chmod(address->sun_path, S_IRUSR | S_IWUSR) != 0) {
        int reason = errno;
        unlink(address->sun_path);
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the socket could not be made the user's alone", reason);
    }
    if (listen(listener->socket, BACKLOG) != 0) {
        int reason = errno;
        unlink(address->sun_path);
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "the socket could not listen", reason);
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
    release_lock(listener);
    weivel_standard_memory_release(listener->path);
    weivel_standard_memory_release(listener->lock_path);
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
    made->lock = -1;
    made->path = weivel_standard_memory_allocate(length + 1);
    made->lock_path = weivel_standard_memory_allocate(length + sizeof LOCK_SUFFIX);
    made->socket = open_socket();
    if (made->path == NULL || made->lock_path == NULL) {
        close_listener_parts(made);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    memcpy(made->path, endpoint, length + 1);
    memcpy(made->lock_path, endpoint, length);
    memcpy(made->lock_path + length, LOCK_SUFFIX, sizeof LOCK_SUFFIX);
    outcome = made->socket < 0 ? failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "no socket could be made", errno)
                               : make_wake_pipe(made, error);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = take_lock(made, error);
    }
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

/**
 * @implNote On the socket itself, since macOS's sosendcheck does not know MSG_DONTWAIT: a send of more than the room
 * left copies what fits and then sleeps until the other side reads.
 */
static int never_sleep_on(int socket) {
    int flags = fcntl(socket, F_GETFL);
    return flags >= 0 && fcntl(socket, F_SETFL, flags | O_NONBLOCK) == 0;
}

static weivel_standard_wire_outcome make_stream(int socket, wire_stream **stream, wire_stream_error *error) {
    wire_stream *made = weivel_standard_memory_allocate(sizeof *made);
    if (made == NULL) {
        close(socket);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    if (!never_sleep_on(socket)) {
        int reason = errno;
        close(socket);
        weivel_standard_memory_release(made);
        return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "the socket could not be kept from blocking", reason);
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
        uid_t user;
        if (!wait_for_connection(listener)) {
            return failed(error, WEIVEL_STANDARD_WIRE_END_OF_STREAM, "the listener was interrupted", 0);
        }
        accepted = accept_connection(listener->socket);
        if (accepted < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == ECONNABORTED) {
                continue;
            }
            return failed(error, WEIVEL_STANDARD_WIRE_BROKEN, "no connection could be accepted", errno);
        }
        if (!read_peer_user(accepted, &user)) {
            close(accepted);
            continue;
        }
        if (user != geteuid()) {
            close(accepted);
            return failed(error, WEIVEL_STANDARD_WIRE_NOT_TRUSTED, "a process of another user connected", 0);
        }
        return make_stream(accepted, stream, error);
    }
}

/** What is at the endpoint must be a socket this user made. */
static weivel_standard_wire_outcome check_socket(const char *endpoint, wire_stream_error *error) {
    struct stat status;
    if (lstat(endpoint, &status) != 0) {
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "nothing listens at the endpoint", errno);
    }
    return S_ISSOCK(status.st_mode) && status.st_uid == geteuid() ? WEIVEL_STANDARD_WIRE_DONE
                                                                  : refuse_occupied(endpoint, error);
}

/**
 * 1 when a listener that is alive holds the endpoint's lock.
 *
 * @implNote macOS refuses a connect to a full queue as it does one to a dead socket, so only the lock tells them apart.
 * F_GETLK sees flock's locks there and takes none itself, where a probing flock could turn a listener away that is just
 * starting. Linux's F_GETLK sees no flock, and there a refused connect means a dead socket.
 */
static int a_listener_lives(const char *endpoint) {
    char lock_path[sizeof((struct sockaddr_un *)0)->sun_path + sizeof LOCK_SUFFIX];
    size_t length = strlen(endpoint);
    struct flock held;
    int lock;
    int lives;
    memcpy(lock_path, endpoint, length);
    memcpy(lock_path + length, LOCK_SUFFIX, sizeof LOCK_SUFFIX);
    lock = open(lock_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (lock < 0) {
        return 0;
    }
    memset(&held, 0, sizeof held);
    held.l_type = F_WRLCK;
    held.l_whence = SEEK_SET;
    lives = fcntl(lock, F_GETLK, &held) == 0 && held.l_type != F_UNLCK;
    close(lock);
    return lives;
}

static void pause_before_the_next_try(void) {
    struct timespec pause = {0, WIRE_STREAM_HUNG_UP_PAUSE * 1000000L};
    nanosleep(&pause, NULL);
}

/** Waits for a connect in progress, or a moment before the next try, asking for a stop at least every step. */
static void wait_to_connect(int socket, int in_progress, uint64_t left) {
    if (in_progress) {
        struct pollfd watched;
        watched.fd = socket;
        watched.events = POLLOUT;
        watched.revents = 0;
        poll(&watched, 1, (int)(left < WIRE_STREAM_CONNECT_STEP ? left : WIRE_STREAM_CONNECT_STEP));
    } else {
        pause_before_the_next_try();
    }
}

/**
 * Connects without blocking, so a listener whose queue is full holds the caller no longer than to `until`: Linux
 * answers EAGAIN for a full queue of a Unix socket and is retried, and a connect in progress is waited on. Answers 0,
 * ETIMEDOUT when the time ran out, ECANCELED once `stop` asked, or why nothing could be connected to.
 */
static int connect_within(int socket, const struct sockaddr_un *address, uint64_t until,
                          const wire_stream_stop *stop) {
    int flags = fcntl(socket, F_GETFL);
    int reason;
    fcntl(socket, F_SETFL, flags | O_NONBLOCK);
    for (;;) {
        uint64_t now = weivel_standard_wire_stream_now();
        int in_progress;
        if (stop != NULL && stop->asked(stop->context)) {
            reason = ECANCELED;
            break;
        }
        reason = connect(socket, (const struct sockaddr *)address, sizeof *address) == 0 ? 0 : errno;
        if (reason == 0 || reason == EISCONN) {
            reason = 0;
            break;
        }
        in_progress = reason == EINPROGRESS || reason == EALREADY;
        if (!in_progress && reason != EAGAIN && reason != EINTR &&
            !(reason == ECONNREFUSED && a_listener_lives(address->sun_path))) {
            break;
        }
        if (now >= until) {
            reason = ETIMEDOUT;
            break;
        }
        wait_to_connect(socket, in_progress, until - now);
    }
    fcntl(socket, F_SETFL, flags);
    return reason;
}

static weivel_standard_wire_outcome refuse_socket(wire_stream_error *error, int reason) {
    switch (reason) {
    case ECANCELED:
        return failed(error, WEIVEL_STANDARD_WIRE_END_OF_STREAM, "the connecting was stopped", 0);
    case ETIMEDOUT:
        return failed(error, WEIVEL_STANDARD_WIRE_REFUSED, "the listener took no connection in time", 0);
    default:
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "nothing listens at the endpoint", reason);
    }
}

/** 1 when the other side is gone, asked before either side sent anything. */
static int has_hung_up(int socket) {
    struct pollfd watched;
    watched.fd = socket;
    watched.events = POLLIN;
    watched.revents = 0;
    return poll(&watched, 1, 0) > 0;
}

/** The listener's user must be this one: END_OF_STREAM when it hung up before the system said who it is. */
static weivel_standard_wire_outcome check_listeners_user(int socket, wire_stream_error *error) {
    uid_t user;
    if (!read_peer_user(socket, &user)) {
        int reason = errno;
        return failed(error, has_hung_up(socket) ? WEIVEL_STANDARD_WIRE_END_OF_STREAM : WEIVEL_STANDARD_WIRE_BROKEN,
                      "the listener's user cannot be read", reason);
    }
    return user == geteuid() ? WEIVEL_STANDARD_WIRE_DONE
                             : failed(error, WEIVEL_STANDARD_WIRE_NOT_TRUSTED,
                                      "a process of another user listens at the endpoint", 0);
}

/** One connection to the listener, its user not read yet, within `until`. */
static weivel_standard_wire_outcome open_connection(const char *endpoint, const struct sockaddr_un *address,
                                                    uint64_t until, const wire_stream_stop *stop, int *opened,
                                                    wire_stream_error *error) {
    int reason;
    weivel_standard_wire_outcome outcome = check_socket(endpoint, error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    *opened = open_socket();
    if (*opened < 0) {
        return failed(error, WEIVEL_STANDARD_WIRE_NO_ENDPOINT, "no socket could be made", errno);
    }
    reason = connect_within(*opened, address, until, stop);
    if (reason != 0) {
        close(*opened);
        return refuse_socket(error, reason);
    }
    if (wire_stream_pause_at != NULL) {
        wire_stream_pause_at(WIRE_STREAM_PAUSE_OPENED);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

/**
 * Connects and checks the listener's user, again until `until` when the listener hangs up before that, as one that holds
 * all the connections it takes does: it is alive, so it is REFUSED at the deadline like a busy one.
 *
 * @implNote Linux remembers the user of a side that hung up, so only macOS comes round again.
 */
static weivel_standard_wire_outcome open_trusted_connection(const char *endpoint, const struct sockaddr_un *address,
                                                            uint64_t until, const wire_stream_stop *stop, int *opened,
                                                            wire_stream_error *error) {
    for (;;) {
        weivel_standard_wire_outcome outcome = open_connection(endpoint, address, until, stop, opened, error);
        if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
            return outcome;
        }
        outcome = check_listeners_user(*opened, error);
        if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
            return outcome;
        }
        close(*opened);
        if (outcome != WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
            return outcome;
        }
        if (weivel_standard_wire_stream_now() >= until) {
            return refuse_socket(error, ETIMEDOUT);
        }
        pause_before_the_next_try();
    }
}

weivel_standard_wire_outcome weivel_standard_wire_stream_connect(const char *endpoint, uint32_t milliseconds,
                                                                 const wire_stream_stop *stop, wire_stream **stream,
                                                                 wire_stream_error *error) {
    struct sockaddr_un address;
    int opened = -1;
    weivel_standard_wire_outcome outcome = address_of(endpoint, &address, error);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = check_directory(endpoint, error);
    }
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = open_trusted_connection(endpoint, &address, weivel_standard_wire_stream_now() + milliseconds, stop,
                                          &opened, error);
    }
    return outcome == WEIVEL_STANDARD_WIRE_DONE ? make_stream(opened, stream, error) : outcome;
}

static int poll_timeout(uint32_t milliseconds) {
    if (milliseconds == WIRE_STREAM_FOREVER) {
        return -1;
    }
    return milliseconds > INT32_MAX ? INT32_MAX : (int)milliseconds;
}

/**
 * 1 when bytes wait to be read or the stream ended, 0 when the wait ran out.
 *
 * @implNote A wait for ever polls too, rather than leaving recv to sleep: macOS's recv on a Unix socket lets go of the
 * socket's lock between checking for a shutdown and going to sleep (to lock the peer in order), so an interrupt that
 * lands there is never seen and the reader sleeps for ever. poll checks and registers under one lock, and once it
 * reports the socket readable recv returns without sleeping.
 */
static int wait_readable(int socket, uint32_t milliseconds) {
    struct pollfd watched;
    int ready;
    watched.fd = socket;
    watched.events = POLLIN;
    do {
        watched.revents = 0;
        ready = poll(&watched, 1, poll_timeout(milliseconds));
    } while (ready < 0 && errno == EINTR);
    return ready != 0;
}

weivel_standard_wire_outcome weivel_standard_wire_stream_receive(wire_stream *stream, void *bytes, size_t length,
                                                                 size_t *received, uint32_t milliseconds) {
    unsigned char *at = bytes;
    *received = 0;
    while (*received < length) {
        ssize_t got;
        if (!wait_readable(stream->socket, milliseconds)) {
            return WIRE_STREAM_TIMED_OUT;
        }
        got = recv(stream->socket, at + *received, length - *received, 0);
        if (got < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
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

static void wait_writable(int socket) {
    struct pollfd watched;
    watched.fd = socket;
    watched.events = POLLOUT;
    watched.revents = 0;
    poll(&watched, 1, -1);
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
        if (put < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            wait_writable(stream->socket);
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

weivel_standard_wire_outcome weivel_standard_wire_stream_receive_some(wire_stream *stream, void *bytes, size_t capacity,
                                                                      size_t *received) {
    *received = 0;
    for (;;) {
        ssize_t got;
        wait_readable(stream->socket, WIRE_STREAM_FOREVER);
        got = recv(stream->socket, bytes, capacity, 0);
        if (got > 0) {
            *received = (size_t)got;
            return WEIVEL_STANDARD_WIRE_DONE;
        }
        if (got < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            continue;
        }
        return got < 0 && errno != ECONNRESET && errno != ENOTCONN ? WEIVEL_STANDARD_WIRE_BROKEN
                                                                   : WEIVEL_STANDARD_WIRE_END_OF_STREAM;
    }
}

int weivel_standard_wire_stream_has_arrived(wire_stream *stream) {
    return wait_readable(stream->socket, 0);
}

size_t weivel_standard_wire_stream_try_send(wire_stream *stream, const void *bytes, size_t length) {
#if defined(MSG_NOSIGNAL)
    int flags = MSG_NOSIGNAL | MSG_DONTWAIT;
#else
    int flags = MSG_DONTWAIT;
#endif
    ssize_t put;
    do {
        put = send(stream->socket, bytes, length, flags);
    } while (put < 0 && errno == EINTR);
    return put > 0 ? (size_t)put : 0;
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
        if (still_holds_endpoint(listener)) {
            unlink(listener->path);
        }
        close_listener_parts(listener);
    }
}

uint64_t weivel_standard_wire_stream_now(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

#if !(defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__))
/** Reads the random device, for a system with neither getrandom nor arc4random_buf. */
static int read_random_device(unsigned char *bytes, size_t length) {
    int device = open("/dev/urandom", O_RDONLY);
    size_t filled = 0;
    if (device < 0) {
        return 0;
    }
    keep_from_children(device);
    while (filled < length) {
        ssize_t got = read(device, bytes + filled, length - filled);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            close(device);
            return 0;
        }
        filled += (size_t)got;
    }
    close(device);
    return 1;
}
#endif

int weivel_standard_wire_stream_random(void *bytes, size_t length) {
#if defined(__linux__)
    unsigned char *at = bytes;
    size_t filled = 0;
    while (filled < length) {
        ssize_t got = getrandom(at + filled, length - filled, 0);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got < 0) {
            return read_random_device(at + filled, length - filled);
        }
        filled += (size_t)got;
    }
    return 1;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(bytes, length);
    return 1;
#else
    return read_random_device(bytes, length);
#endif
}
