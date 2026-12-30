#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__)
/** Apple's headers hide mkdtemp and the other calls the tests use under a strict _POSIX_C_SOURCE otherwise. */
#define _DARWIN_C_SOURCE
#endif

#include "endpoints.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <process.h>
#include <windows.h>
#else
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

const uint8_t TEST_SECRET[33] = "a session secret, 32 bytes long!";
const uint8_t TEST_WRONG_SECRET[33] = "a session secret, 32 bytes long?";

static char directory[512];
static unsigned counter;

int endpoints_begin(void) {
#if defined(_WIN32)
    return 1;
#else
    const char *base = getenv("TMPDIR");
    snprintf(directory, sizeof directory, "%s/weivel-wire-XXXXXX", base == NULL || base[0] == '\0' ? "/tmp" : base);
    return mkdtemp(directory) != NULL;
#endif
}

void endpoints_end(void) {
#if !defined(_WIN32)
    rmdir(directory);
#endif
}

const char *endpoints_directory(void) {
    return directory;
}

void fresh_endpoint(char *endpoint, size_t capacity) {
#if defined(_WIN32)
    snprintf(endpoint, capacity, "\\\\.\\pipe\\weivel-wire-test-%d-%u", _getpid(), counter++);
#else
    snprintf(endpoint, capacity, "%s/e%u", directory, counter++);
#endif
}

weivel_standard_wire_session session_of(const uint8_t *secret, size_t secret_length, uint32_t milliseconds) {
    weivel_standard_wire_session session;
    memset(&session, 0, sizeof session);
    session.size = (uint32_t)sizeof session;
    session.secret = secret;
    session.secret_length = secret_length;
    session.deadline_milliseconds = milliseconds;
    return session;
}

weivel_standard_wire_listener *listen_at(const char *endpoint) {
    weivel_standard_wire_listener *listener = NULL;
    weivel_standard_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    if (weivel_standard_wire_listen(endpoint, &listener, &refusal) != WEIVEL_STANDARD_WIRE_DONE) {
        fprintf(stderr, "listen_at %s: %s\n", endpoint, refusal.detail == NULL ? "" : refusal.detail);
        exit(2);
    }
    return listener;
}

weivel_standard_wire_buffer empty_buffer(void) {
    weivel_standard_wire_buffer buffer;
    memset(&buffer, 0, sizeof buffer);
    buffer.size = (uint32_t)sizeof buffer;
    return buffer;
}

#if defined(_WIN32)

int make_untrusted_endpoint(untrusted_endpoint *made) {
    wchar_t name[600];
    SECURITY_DESCRIPTOR lets_nobody_in;
    SECURITY_ATTRIBUTES attributes;
    BYTE access[64];
    fresh_endpoint(made->endpoint, sizeof made->endpoint);
    MultiByteToWideChar(CP_UTF8, 0, made->endpoint, -1, name, 600);
    if (!InitializeAcl((PACL)access, sizeof access, ACL_REVISION) ||
        !InitializeSecurityDescriptor(&lets_nobody_in, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&lets_nobody_in, TRUE, (PACL)access, FALSE)) {
        return 0;
    }
    attributes.nLength = sizeof attributes;
    attributes.lpSecurityDescriptor = &lets_nobody_in;
    attributes.bInheritHandle = FALSE;
    made->pipe = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0, &attributes);
    return made->pipe != INVALID_HANDLE_VALUE;
}

void remove_untrusted_endpoint(untrusted_endpoint *made) {
    CloseHandle(made->pipe);
}

int raw_connect(const char *endpoint, raw_connection *connection) {
    wchar_t name[600];
    MultiByteToWideChar(CP_UTF8, 0, endpoint, -1, name, 600);
    connection->pipe = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    return connection->pipe != INVALID_HANDLE_VALUE;
}

size_t raw_read(raw_connection *connection, uint8_t *bytes, size_t capacity, unsigned milliseconds) {
    size_t total = 0;
    unsigned waited;
    for (waited = 0; waited <= milliseconds && total < capacity; waited += 10) {
        DWORD available = 0;
        DWORD got = 0;
        if (!PeekNamedPipe(connection->pipe, NULL, 0, NULL, &available, NULL)) {
            break;
        }
        if (available == 0) {
            Sleep(10);
            continue;
        }
        if (!ReadFile(connection->pipe, bytes + total, (DWORD)(capacity - total < available ? capacity - total
                                                                                            : available),
                      &got, NULL)) {
            break;
        }
        total += got;
    }
    return total;
}

int raw_write(raw_connection *connection, const uint8_t *bytes, size_t length) {
    DWORD written = 0;
    return WriteFile(connection->pipe, bytes, (DWORD)length, &written, NULL) && written == length;
}

void raw_close(raw_connection *connection) {
    CloseHandle(connection->pipe);
}

#else

int make_untrusted_endpoint(untrusted_endpoint *made) {
    snprintf(made->directory, sizeof made->directory, "%s/reached%u", directory, counter++);
    snprintf(made->endpoint, sizeof made->endpoint, "%s/e", made->directory);
    return mkdir(made->directory, 0700) == 0 && chmod(made->directory, 0755) == 0;
}

void remove_untrusted_endpoint(untrusted_endpoint *made) {
    rmdir(made->directory);
}

int raw_connect(const char *endpoint, raw_connection *connection) {
    struct sockaddr_un address;
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, endpoint, strlen(endpoint) + 1);
    connection->socket = socket(AF_UNIX, SOCK_STREAM, 0);
    return connection->socket >= 0 &&
           connect(connection->socket, (const struct sockaddr *)&address, sizeof address) == 0;
}

size_t raw_read(raw_connection *connection, uint8_t *bytes, size_t capacity, unsigned milliseconds) {
    size_t total = 0;
    struct pollfd watched;
    watched.fd = connection->socket;
    watched.events = POLLIN;
    while (total < capacity && poll(&watched, 1, (int)milliseconds) > 0) {
        ssize_t got = recv(connection->socket, bytes + total, capacity - total, 0);
        if (got <= 0) {
            break;
        }
        total += (size_t)got;
    }
    return total;
}

int raw_write(raw_connection *connection, const uint8_t *bytes, size_t length) {
    return send(connection->socket, bytes, length, 0) == (ssize_t)length;
}

void raw_close(raw_connection *connection) {
    close(connection->socket);
}

#endif
