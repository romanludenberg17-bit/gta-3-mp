/* Server -bot mode: a single client must see "TestBot" circling around it. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../shared/mpnet.h"

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    srand((unsigned)getpid());
    int port = 20000 + rand() % 20000;
    char ports[16];
    snprintf(ports, sizeof ports, "%d", port);
    pid_t srv = fork();
    if (srv == 0) {
        if (!freopen("/dev/null", "r", stdin) || !freopen("/dev/null", "w", stdout))
            _exit(126);
        execl(argv[1], argv[1], "-p", ports, "-bot", (char *)NULL);
        _exit(127);
    }
    struct timespec d = {0, 300000000};
    nanosleep(&d, NULL);
    mpn_configure("127.0.0.1", port, "Solo", 0);
    mp_state me = {0};
    me.pos[0] = 100; me.pos[1] = 200; me.pos[2] = 10;
    float minr = 1e9f, maxr = 0, min_x = 1e9f, max_x = -1e9f;
    int samples = 0;
    uint64_t t0 = now_ms();
    while (now_ms() - t0 < 4000) {
        mpn_tick(now_ms(), &me);
        for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++) {
            mpn_remote_t *r = &mpn_remote[i];
            if (r->used && r->has_state && !strcmp(r->nick, "TestBot")) {
                float dx = r->st.pos[0] - 100, dy = r->st.pos[1] - 200;
                float rr = sqrtf(dx * dx + dy * dy);
                if (rr < minr) minr = rr;
                if (rr > maxr) maxr = rr;
                if (r->st.pos[0] < min_x) min_x = r->st.pos[0];
                if (r->st.pos[0] > max_x) max_x = r->st.pos[0];
                samples++;
            }
        }
        nanosleep(&(struct timespec){0, 10000000}, NULL);
    }
    kill(srv, SIGTERM);
    waitpid(srv, NULL, 0);
    int ok = samples > 50 && fabsf(minr - 6) < 0.1f && fabsf(maxr - 6) < 0.1f && max_x - min_x > 3;
    printf("test_bot: samples=%d r=[%.2f..%.2f] x-span=%.1f -> %s\n", samples, minr, maxr,
           max_x - min_x, ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
