/*
 * Tiny portability layer for the server: POSIX (Linux/macOS) and Windows
 * (MinGW-w64). Sockets, monotonic time, console input thread.
 */
#ifndef GTA3MP_PLATFORM_H
#define GTA3MP_PLATFORM_H

#ifdef _WIN32
#  ifndef _WIN32_WINNT
#    define _WIN32_WINNT 0x0601
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include <mstcpip.h>
#  include <io.h>
#  ifndef SIO_UDP_CONNRESET
#    define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#  endif
   typedef SOCKET sock_t;
   typedef int socklen_t_;
#  define SOCK_INVALID INVALID_SOCKET
#  define sock_close closesocket
#  define sock_errno() WSAGetLastError()
#  define SOCK_EWOULDBLOCK WSAEWOULDBLOCK
#  define isatty_ _isatty
#else
#  include <arpa/inet.h>
#  include <errno.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <poll.h>
#  include <pthread.h>
#  include <sys/socket.h>
#  include <sys/time.h>
#  include <unistd.h>
   typedef int sock_t;
   typedef socklen_t socklen_t_;
#  define SOCK_INVALID (-1)
#  define sock_close close
#  define sock_errno() errno
#  define SOCK_EWOULDBLOCK EWOULDBLOCK
#  define isatty_ isatty
#endif

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static inline int net_init(void)
{
#ifdef _WIN32
    WSADATA w;
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    return WSAStartup(MAKEWORD(2, 2), &w) == 0 ? 0 : -1;
#else
    return 0;
#endif
}

static inline uint64_t now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

static inline void sleep_ms(int ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
#endif
}

static inline void sock_nonblock(sock_t s)
{
#ifdef _WIN32
    u_long one = 1;
    ioctlsocket(s, FIONBIO, &one);
    /* Windows reports ICMP "port unreachable" from a vanished client as
     * WSAECONNRESET on the next recvfrom; turn that off for UDP. */
    BOOL off = FALSE;
    DWORD ret = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &ret, NULL, NULL);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
}

static inline void sock_timeouts(sock_t s, int ms)
{
#ifdef _WIN32
    DWORD t = (DWORD)ms;
#else
    struct timeval t = {ms / 1000, (ms % 1000) * 1000};
#endif
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&t, sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&t, sizeof t);
}

/* Wait until the socket is readable or `ms` elapsed. */
/* the last socket error was "no data right now" */
static inline int sock_would_block(void)
{
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAECONNRESET || e == WSAEMSGSIZE;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ECONNREFUSED;
#endif
}

static inline void sleep_ms_(int ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
#endif
}

#ifdef _WIN32
#ifndef ENABLE_QUICK_EDIT_MODE
#define ENABLE_QUICK_EDIT_MODE 0x0040
#endif
#ifndef ENABLE_EXTENDED_FLAGS
#define ENABLE_EXTENDED_FLAGS 0x0080
#endif
#endif

static inline int sock_wait(sock_t s, int ms)
{
#ifdef _WIN32
    WSAPOLLFD p = {s, POLLRDNORM, 0};
    return WSAPoll(&p, 1, ms);
#else
    struct pollfd p = {s, POLLIN, 0};
    return poll(&p, 1, ms);
#endif
}

/* ---- console input: a reader thread hands complete lines to the loop ---- */
typedef struct {
    char line[256];
    volatile int ready;   /* 1 = line waiting for the main loop */
    volatile int eof;
} console_t;

static console_t g_console;

#ifdef _WIN32
static DWORD WINAPI console_thread(LPVOID arg)
#else
static void *console_thread(void *arg)
#endif
{
    (void)arg;
    char buf[256];
#ifdef _WIN32
    /* real console: read UTF-16 and convert, so Cyrillic chat works */
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    if (GetConsoleMode(in, &mode)) {
        wchar_t w[256];
        DWORD n;
        while (ReadConsoleW(in, w, 255, &n, NULL) && n > 0) {
            w[n] = 0;
            int k = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, buf, sizeof buf - 1, NULL, NULL);
            buf[k > 0 ? k : 0] = 0;
            while (g_console.ready)
                sleep_ms(10);
            memcpy(g_console.line, buf, sizeof buf);
            __sync_synchronize();
            g_console.ready = 1;
        }
        g_console.eof = 1;
        return 0;
    }
#endif
    while (fgets(buf, sizeof buf, stdin)) {
        while (g_console.ready)
            sleep_ms(10);
        memcpy(g_console.line, buf, sizeof buf);
        __sync_synchronize();
        g_console.ready = 1;
    }
    g_console.eof = 1;
    return 0;
}

static inline void console_start(void)
{
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, console_thread, NULL, 0, NULL);
    if (h)
        CloseHandle(h);
#else
    pthread_t t;
    if (pthread_create(&t, NULL, console_thread, NULL) == 0)
        pthread_detach(t);
#endif
}

/* returns 1 and copies the line if one is waiting */
static inline int console_poll(char *out, size_t cap)
{
    if (!g_console.ready)
        return 0;
    __sync_synchronize();
    snprintf(out, cap, "%s", g_console.line);
    g_console.ready = 0;
    return 1;
}

#endif
