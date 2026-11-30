// Compiled with mingw-w64 on MSYS2: gcc -o winserver winserver.c -lws2_32
// This statically links libws2_32.a, which contains small stubs that
// redirect to ws2_32.dll (much like ws2_32.lib)
// Could also define (after the headers):
// #pragma comment(lib, "Ws2_32.lib")

// Can also use pthread-style functions with mingw-w64 by installing
// winpthreads and statically linking it with -static [-pthread]

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <Windows.h>
#include <winsock2.h>
#include <WS2tcpip.h>

static const unsigned short PORT_NUMBER = 8080;
static SOCKET server_socket;
static HANDLE mutex, binary_semaphore;
static unsigned long long counter = 0;

// Thread-local: client threads report errors concurrently, and a single
// shared buffer would let one thread's message overwrite another's.
// __thread is a GCC/Clang extension that MSVC rejects, so use MSVC's spelling there
#ifdef _MSC_VER
#define THREAD_LOCAL __declspec(thread)
#else
#define THREAD_LOCAL __thread
#endif
static THREAD_LOCAL char error_message[1024];

typedef struct sock_info {
    SOCKET          client_socket;
    struct in_addr  client_address;
} sock_info;

enum nettype {
    IPv4,
    IPv6,
};

static char *StrGetLastError(DWORD error_code)
{
    LPSTR messageBuffer = NULL;

    FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER |
                   FORMAT_MESSAGE_FROM_SYSTEM |
                   FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL,
                   error_code,
                   MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                   (LPSTR) &messageBuffer,
                   0,
                   NULL);

    if (messageBuffer == NULL) { // FormatMessageA failed
        snprintf(error_message, sizeof(error_message), "error %lu", (unsigned long) error_code);
        return error_message;
    }
    strncpy(error_message, messageBuffer, sizeof(error_message) - 1);
    error_message[sizeof(error_message) - 1] = '\0';
    LocalFree(messageBuffer);

    return error_message;
}

/**
 * @brief Thread that handles each client connection.
 *
 * @param arg pointer to a heap-allocated sock_info struct (freed here)
 * @return 0
 */
static DWORD WINAPI client_handler(LPVOID arg)
{
    char server_message[4096], content[128], content_length[64], date[64];
    char client_message[4096], *headers_begin;
    sock_info *socket_info;
    SOCKET client_socket;
    struct in_addr client_address;
    time_t curr_time;
    int n;

    // Each thread gets its own copy of sock_info, so the main loop can't
    // overwrite it with the next connection's socket before we read it
    socket_info = (sock_info *) arg;
    client_socket = socket_info->client_socket;
    client_address = socket_info->client_address;
    free(socket_info);

    // Reading the request happens here rather than in main() so that a slow
    // or silent client only holds up its own thread, not the accept loop.
    // pass MSG_WAITALL in 4th argument to recv to wait for client_message to fill up entirely
    if ((n = recv(client_socket, client_message, sizeof(client_message) - 1, 0)) <= 0) {
        if (n == SOCKET_ERROR) {
            fprintf(stderr, "recv: %s\n", StrGetLastError(WSAGetLastError()));
        }
        goto close_client;
    }
    client_message[n] = '\0'; // recv doesn't NUL-terminate
    if ((headers_begin = strstr(client_message, "\r\n")) != NULL) {
        *headers_begin = '\0';
    }
    // Only accepting HTTP GET requests
    if (strncmp(client_message, "GET", 3) != 0) {
        goto close_client;
    }
    printf("%s\n", client_message);

    // critical section
    WaitForSingleObject(mutex, INFINITE); // using a mutex
    // WaitForSingleObject(binary_semaphore, INFINITE); // using a binary semaphore
    ++counter;
    printf("Handling request #%llu\n", counter);
    // ReleaseSemaphore(binary_semaphore, 1, NULL);
    ReleaseMutex(mutex);

    strcpy(server_message, "HTTP/1.1 200 OK\r\n");

    curr_time = time(NULL);
    // The Microsoft C runtime's gmtime uses a per-thread buffer, so it's safe here
    strftime(date, 64, "Date: %a, %d %b %Y %X GMT\r\n", gmtime(&curr_time));
    strcat(server_message, date);

    strcat(server_message, "Server: Web Server\r\n");
    strcat(server_message, "Last-Modified: Thu, 04 Apr 2024 16:45:18 GMT\r\n");
    strcat(server_message, "Accept-Ranges: bytes\r\n");

    strcpy(content, "What's up? This server was written in Win32 C. Your IP address is ");
    inet_ntop(AF_INET, &client_address, content + strlen(content), INET_ADDRSTRLEN);
    strcat(content, "\r\n");

    sprintf(content_length, "Content-Length: %zu\r\n", strlen(content));
    strcat(server_message, content_length);
    strcat(server_message, "Content-Type: text/html\r\n\r\n");
    strcat(server_message, content);

    if (send(client_socket, server_message, (int) strlen(server_message), 0) == SOCKET_ERROR) {
        fprintf(stderr, "send: %s\n", StrGetLastError(WSAGetLastError()));
    }

close_client:
    // Always close the socket, even after an error, so sockets don't leak
    if (shutdown(client_socket, SD_SEND) == SOCKET_ERROR && WSAGetLastError() != WSAENOTCONN) {
        fprintf(stderr, "shutdown: %s\n", StrGetLastError(WSAGetLastError()));
    }
    if (closesocket(client_socket) == SOCKET_ERROR) {
        fprintf(stderr, "closesocket: %s\n", StrGetLastError(WSAGetLastError()));
    }
    return 0;
}

/**
 * @brief Signal handler for Ctrl + C (SIGINT).
 *
 * @param signum unused
 */
static void signal_handler(int signum)
{
    (void) signum;
    if (closesocket(server_socket) < 0) {
        fprintf(stderr, "closesocket: %s\n", StrGetLastError(WSAGetLastError()));
    }
    WSACleanup();
    exit(0);
}

/**
 * @brief Main server loop for the web server.
 *
 * @return 0
 */
int main(int argc, char *argv[])
{
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    unsigned short port_number = 0;
    WSADATA wsaData;
    SOCKET client_socket;
    int err, client_connection_size;
    struct sockaddr_in server_connection = {0}, client_connection;
    HANDLE fildes[2], new_thread;
    sock_info *socket_info;
    char date[30] = {0}, addr[INET_ADDRSTRLEN], date_command[] = "date";
    DWORD date_length = 0, recv_timeout_ms = 10000;
    BOOL reuseaddr = TRUE;
    struct addrinfo *ipaddrs, *res, hints = {0};

    enum nettype net_type = IPv4;
    switch (net_type)
    {
    case IPv4:
        puts("Using IPv4");
        break;
    case IPv6:
        puts("Using IPv6");
        break;
    default:
        puts("Unknown protocol.");
        break;
    }

    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;
    if (!CreatePipe(&fildes[0], &fildes[1], &sa, 0)) {
        fprintf(stderr, "CreatePipe: %s\n", StrGetLastError(GetLastError()));
        exit(1);
    }
    SetHandleInformation(fildes[0], HANDLE_FLAG_INHERIT, 0);

    si.cb = sizeof(STARTUPINFOA);
    si.hStdOutput = fildes[1];
    si.dwFlags |= STARTF_USESTDHANDLES;
    // "date" is a cmd.exe built-in rather than a program (unless e.g. MSYS2's
    // date.exe is on PATH), so failing to run it isn't fatal
    if (CreateProcessA(NULL, date_command, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(fildes[1]);
        fildes[1] = NULL;
        // ReadFile needs somewhere to store the byte count for synchronous
        // reads, and the result isn't NUL-terminated
        if (ReadFile(fildes[0], date, sizeof(date) - 1, &date_length, NULL)) {
            date[date_length] = '\0';
            printf("Current time: %s\n", date);
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    } else {
        fprintf(stderr, "CreateProcessA: %s\n", StrGetLastError(GetLastError()));
    }
    if (fildes[1] != NULL) {
        CloseHandle(fildes[1]);
    }
    CloseHandle(fildes[0]);

    if ((err = WSAStartup(MAKEWORD(2, 2), &wsaData)) != 0) {
        fprintf(stderr, "WSAStartup: %s\n", StrGetLastError(err));
        exit(1);
    }

    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = 0;
    hints.ai_protocol = IPPROTO_TCP; // can be 0 since TCP is implied by SOCK_STREAM
    if ((err = getaddrinfo("www.google.com", NULL, &hints, &ipaddrs)) != 0) {
        // ipaddrs is not set on failure, so it must not be used or freed
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(err));
    } else {
        puts("IPv4 addresses associated with www.google.com:");
        for (res = ipaddrs; res != NULL; res = res->ai_next) {
            inet_ntop(res->ai_family, &((struct sockaddr_in *)res->ai_addr)->sin_addr, addr, sizeof(addr));
            printf("%s\n", addr);
        }
        freeaddrinfo(ipaddrs);
    }

    if (argc == 2) {
        // strtol instead of atoi + a cast to unsigned short, which silently
        // wrapped values like 75536 around to 10000. Anything that isn't a
        // whole number in [10000, 65535] falls back to the default port.
        char *end;
        long parsed;
        errno = 0;
        parsed = strtol(argv[1], &end, 10);
        if (errno == 0 && end != argv[1] && *end == '\0' && parsed >= 10000 && parsed <= 65535) {
            port_number = (unsigned short) parsed;
        }
    }

    mutex = CreateMutexA(NULL, FALSE, NULL);
    if (mutex == NULL) {
        fprintf(stderr, "CreateMutexA: %s\n", StrGetLastError(GetLastError()));
        exit(1);
    }

    binary_semaphore = CreateSemaphoreA(NULL, 1, 1, NULL);
    if (binary_semaphore == NULL) {
        fprintf(stderr, "CreateSemaphoreA: %s\n", StrGetLastError(GetLastError()));
        exit(1);
    }

    // To support IPv6 as well, you could create an AF_INET6 socket and
    // initially use FD_ZERO() and FD_SET(), and then select() and FD_ISSET()
    // to poll desired file descriptors (our sockets) to see which sockets are
    // currently readable.
    //
    // This happens synchronously, so maybe 2 separate threads are desired.
    if ((server_socket = socket(AF_INET, SOCK_STREAM, 0)) == INVALID_SOCKET) {
        fprintf(stderr, "socket: %s\n", StrGetLastError(WSAGetLastError()));
        exit(1);
    }
    signal(SIGINT, signal_handler);
    // SO_REUSEADDR takes a BOOL (the old code passed the string "1" with
    // sizeof(char *), reading past the end of the literal)
    if (setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, (const char *) &reuseaddr, sizeof(reuseaddr)) == SOCKET_ERROR) {
        fprintf(stderr, "setsockopt: %s\n", StrGetLastError(WSAGetLastError()));
        goto cleanup;
    }

    server_connection.sin_family = AF_INET;
    if (port_number >= 10000) {
        server_connection.sin_port = htons(port_number);
    } else {
        server_connection.sin_port = htons(PORT_NUMBER);
    }
    // inet_pton(AF_INET6, "::1", &server_connection.sin6_addr.s6_addr) for IPv6
    server_connection.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server_socket, (struct sockaddr *) &server_connection,
            (int) sizeof(server_connection)) == SOCKET_ERROR) {
        fprintf(stderr, "bind: %s\n", StrGetLastError(WSAGetLastError()));
        goto cleanup;
    }

    if (listen(server_socket, SOMAXCONN) == SOCKET_ERROR) {
        fprintf(stderr, "listen: %s\n", StrGetLastError(WSAGetLastError()));
        goto cleanup;
    }

    while (1) {
        memset(&client_connection, 0, sizeof(client_connection));
        client_connection_size = (int) sizeof(client_connection);
        // To connect to a server:
        // struct sockaddr_in connection;
        // connection.sin_family = AF_INET;
        // connection.sin_port = htons(5000);
        // connection.sin_addr.s_addr = inet_addr("127.0.0.1");
        // SOCKET sock = socket(AF_INET, SOCK_STREAM, 0);
        // connect(sock, (struct sockaddr *) &connection, sizeof(connection));
        if ((client_socket = accept(server_socket,
                (struct sockaddr *) &client_connection,
                &client_connection_size)) == INVALID_SOCKET) {
            // Errors like WSAECONNRESET (client gave up) or WSAEMFILE only
            // affect one connection; keep serving
            fprintf(stderr, "accept: %s\n", StrGetLastError(WSAGetLastError()));
            continue;
        }

        // Bound how long an idle client can tie up its thread (on Windows,
        // SO_RCVTIMEO is a DWORD in milliseconds)
        if (setsockopt(client_socket, SOL_SOCKET, SO_RCVTIMEO, (const char *) &recv_timeout_ms, sizeof(recv_timeout_ms)) == SOCKET_ERROR) {
            fprintf(stderr, "setsockopt: %s\n", StrGetLastError(WSAGetLastError()));
        }

        // would need to deep copy sin6_addr to client_address for IPv6
        // Allocated per connection; client_handler frees it. (Passing the
        // address of one shared struct let the next accept() overwrite it
        // before the thread had read it.)
        if ((socket_info = malloc(sizeof(*socket_info))) == NULL) {
            fprintf(stderr, "malloc: %s\n", strerror(errno));
            closesocket(client_socket);
            continue;
        }
        *socket_info = (sock_info) {
            .client_socket = client_socket,
            .client_address = client_connection.sin_addr,
        };
        if ((new_thread = CreateThread(NULL, 0, client_handler,
                socket_info, 0, NULL)) == NULL) {
            fprintf(stderr, "CreateThread: %s\n", StrGetLastError(GetLastError()));
            free(socket_info);
            closesocket(client_socket);
            continue;
        }
        // Closing the handle doesn't stop the thread; it just means we don't
        // need to track it (like pthread_detach)
        CloseHandle(new_thread);
    }

cleanup:
    if (closesocket(server_socket) == SOCKET_ERROR) {
        fprintf(stderr, "closesocket: %s\n", StrGetLastError(WSAGetLastError()));
    }
    WSACleanup();
    return 1;
}
