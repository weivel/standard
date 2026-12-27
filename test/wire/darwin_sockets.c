#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>

#define LOCK_DROPPED_NANOSECONDS (20 * 1000000L)

ssize_t __real_recv(int descriptor, void *bytes, size_t length, int flags);
ssize_t __real_send(int descriptor, const void *bytes, size_t length, int flags);
int __real_connect(int descriptor, const struct sockaddr *address, socklen_t length);

/**
 * recv as macOS runs it on a Unix stream socket, linked over the real one with --wrap so Linux shows what macOS does:
 * soreceive checks for a shutdown, lets go of the socket's lock while uipc_rcvd locks the peer in order, then sleeps
 * until data arrives without checking for a shutdown again. An interrupt that lands in that window is never seen, so a
 * reader that went to sleep in recv rather than in poll sleeps for ever.
 */
ssize_t __wrap_recv(int descriptor, void *bytes, size_t length, int flags);

ssize_t __wrap_recv(int descriptor, void *bytes, size_t length, int flags) {
    struct pollfd watched;
    struct timespec dropped = {0, LOCK_DROPPED_NANOSECONDS};
    char peeked;
    watched.fd = descriptor;
    watched.events = POLLIN;
    watched.revents = 0;
    if ((flags & MSG_DONTWAIT) != 0 || poll(&watched, 1, 0) > 0) {
        return __real_recv(descriptor, bytes, length, flags);
    }
    nanosleep(&dropped, NULL);
    for (;;) {
        if (__real_recv(descriptor, &peeked, 1, MSG_PEEK | MSG_DONTWAIT) > 0) {
            return __real_recv(descriptor, bytes, length, flags);
        }
        nanosleep(&dropped, NULL);
    }
}

/**
 * send as macOS runs it: sosendcheck does not know MSG_DONTWAIT, so on a socket that may sleep a send of more than the
 * room left sleeps until the other side reads.
 */
ssize_t __wrap_send(int descriptor, const void *bytes, size_t length, int flags);

ssize_t __wrap_send(int descriptor, const void *bytes, size_t length, int flags) {
    return __real_send(descriptor, bytes, length, flags & ~MSG_DONTWAIT);
}

/**
 * connect as macOS answers it on a Unix socket: a listener whose backlog is full refuses with ECONNREFUSED, as a socket
 * nothing holds does, where Linux answers a connect that does not wait with EAGAIN.
 */
int __wrap_connect(int descriptor, const struct sockaddr *address, socklen_t length);

int __wrap_connect(int descriptor, const struct sockaddr *address, socklen_t length) {
    int connected = __real_connect(descriptor, address, length);
    if (connected != 0 && errno == EAGAIN && address->sa_family == AF_UNIX) {
        errno = ECONNREFUSED;
    }
    return connected;
}

int __real_getsockopt(int descriptor, int level, int name, void *value, socklen_t *length);

/** getsockopt as macOS's getpeereid answers: the user of a side that hung up is not told, where Linux remembers it. */
int __wrap_getsockopt(int descriptor, int level, int name, void *value, socklen_t *length);

int __wrap_getsockopt(int descriptor, int level, int name, void *value, socklen_t *length) {
    struct pollfd watched;
    watched.fd = descriptor;
    watched.events = 0;
    watched.revents = 0;
    if (level == SOL_SOCKET && name == SO_PEERCRED && poll(&watched, 1, 0) > 0) {
        errno = ENOTCONN;
        return -1;
    }
    return __real_getsockopt(descriptor, level, name, value, length);
}

int __real_fcntl(int descriptor, int command, ...);

/**
 * fcntl's F_GETLK as macOS answers it: it sees the lock flock holds on the file too, where Linux keeps the two kinds
 * apart.
 */
static int fcntl_seeing_flocks(int descriptor, int command, void *argument) {
    if (command != F_GETLK) {
        return __real_fcntl(descriptor, command, argument);
    }
    if (flock(descriptor, LOCK_EX | LOCK_NB) == 0) {
        flock(descriptor, LOCK_UN);
        ((struct flock *)argument)->l_type = F_UNLCK;
    }
    return 0;
}

int __wrap_fcntl(int descriptor, int command, ...);
int __wrap_fcntl64(int descriptor, int command, ...);

int __wrap_fcntl(int descriptor, int command, ...) {
    va_list rest;
    void *argument;
    va_start(rest, command);
    argument = va_arg(rest, void *);
    va_end(rest);
    return fcntl_seeing_flocks(descriptor, command, argument);
}

int __wrap_fcntl64(int descriptor, int command, ...) {
    va_list rest;
    void *argument;
    va_start(rest, command);
    argument = va_arg(rest, void *);
    va_end(rest);
    return fcntl_seeing_flocks(descriptor, command, argument);
}
