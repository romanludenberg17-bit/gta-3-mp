/*
 * Host-side integration test: starts the real server binary on a random
 * port, connects N bot clients through shared/mpnet.c and checks that
 *   - every bot gets WELCOME and sees all other bots in the roster,
 *   - SYNC states are relayed with correct contents,
 *   - chat messages are delivered exactly once to every bot,
 *   - a leaving bot disappears from the others' roster.
 *
 * Each bot is a separate process (mpnet keeps global state).
 * Build & run: python3 tests/run_tests.py
 */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../shared/mpnet.h"

#define NBOTS 3

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void sleep_ms(int ms)
{
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

#define FAIL(...) do { fprintf(stderr, "bot%d FAIL: ", idx); fprintf(stderr, __VA_ARGS__); \
                       fprintf(stderr, "\n"); exit(1); } while (0)

static int run_bot(int idx, int port)
{
    char nick[GTA3MP_NICK_LEN];
    snprintf(nick, sizeof nick, "Bot_%d", idx);
    if (mpn_configure("127.0.0.1", port, nick, (uint16_t)(10 + idx)) != 0)
        FAIL("configure");

    mp_state me;
    memset(&me, 0, sizeof me);
    me.pos[0] = 100.0f * idx;
    me.pos[1] = -50.0f;
    me.pos[2] = 10.0f;
    me.heading = 0.5f * idx;
    me.move_state = MP_MOVE_RUN;
    me.health = 100;
    me.model = (uint16_t)(10 + idx);

    uint64_t t0 = now_ms();
    int chatted = 0, got_chat[NBOTS] = {0};
    int phase = 0;                  /* 0: wait for all, 1: chatted, waiting */
    while (now_ms() - t0 < 8000) {
        me.pos[2] = 10.0f + (float)((now_ms() - t0) % 1000) / 1000.0f;
        mpn_tick(now_ms(), &me);

        int seen = 0, states_ok = 1;
        for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++) {
            if (!mpn_remote[i].used || i == mpn_my_id)
                continue;
            seen++;
            mpn_remote_t *r = &mpn_remote[i];
            int other = r->nick[4] - '0';
            if (!r->has_state || r->st.model != 10 + other ||
                r->st.pos[0] != 100.0f * other || r->st.move_state != MP_MOVE_RUN)
                states_ok = 0;
        }
        for (int k = 0; k < mpn_chat_count; k++) {
            const char *t = mpn_chat[k].text;
            const char *p = strstr(t, "hello from ");
            if (p) {
                int from = p[11] - '0';
                if (from >= 0 && from < NBOTS)
                    got_chat[from]++;
            }
        }
        if (mpn_status() == MPN_CONNECTED && seen == NBOTS - 1 && states_ok && !chatted) {
            char msg[64];
            snprintf(msg, sizeof msg, "hello from %d", idx);
            if (mpn_send_chat(msg) == 0)
                chatted = 1;
            phase = 1;
        }
        int all_chat = 1;
        for (int i = 0; i < NBOTS; i++)
            if (got_chat[i] != 1)
                all_chat = 0;
        if (phase == 1 && all_chat) {
            /* bot 0 leaves first; the others must see it disappear */
            if (idx == 0) {
                sleep_ms(300);
                mpn_disconnect();
                mpn_tick(now_ms(), NULL);
                printf("bot%d OK (id %d, server '%s')\n", idx, mpn_my_id, mpn_server_name);
                return 0;
            }
            int bot0_present = 0;
            for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++)
                if (mpn_remote[i].used && strcmp(mpn_remote[i].nick, "Bot_0") == 0)
                    bot0_present = 1;
            if (!bot0_present) {
                printf("bot%d OK (id %d)\n", idx, mpn_my_id);
                /* keep ticking a bit so the others finish */
                uint64_t t1 = now_ms();
                while (now_ms() - t1 < 1500) {
                    mpn_tick(now_ms(), &me);
                    sleep_ms(10);
                }
                return 0;
            }
        }
        /* chat history counts are recomputed each loop */
        memset(got_chat, 0, sizeof got_chat);
        sleep_ms(10);
    }
    FAIL("timeout: status=%s chatted=%d chat_count=%d", mpn_status_text(), chatted, mpn_chat_count);
}

static pid_t start_server(const char *bin, const char *port)
{
    pid_t p = fork();
    if (p == 0) {
        if (!freopen("/dev/null", "r", stdin)) _exit(126);
        if (!freopen("/dev/null", "w", stdout)) _exit(126);
        execl(bin, bin, "-p", port, "-n", "TestServer", (char *)NULL);
        _exit(127);
    }
    sleep_ms(300);
    return p;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s path/to/gta3mp-server\n", argv[0]);
        return 2;
    }
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    int port = 20000 + rand() % 20000;
    char ports[16];
    snprintf(ports, sizeof ports, "%d", port);

    pid_t srv = fork();
    if (srv == 0) {
        if (!freopen("/dev/null", "r", stdin)) _exit(126);
        execl(argv[1], argv[1], "-p", ports, "-n", "TestServer", (char *)NULL);
        _exit(127);
    }
    sleep_ms(300);

    pid_t bots[NBOTS];
    for (int i = 0; i < NBOTS; i++) {
        bots[i] = fork();
        if (bots[i] == 0)
            _exit(run_bot(i, port));
        sleep_ms(50);
    }
    int ok = 1;
    for (int i = 0; i < NBOTS; i++) {
        int st;
        waitpid(bots[i], &st, 0);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
            ok = 0;
    }
    kill(srv, SIGTERM);
    waitpid(srv, NULL, 0);

    /* reconnect: the server dies (PC restarted, router dropped the mapping) and
     * comes back; the client must find it again by itself, with a fresh socket */
    if (ok) {
        srv = start_server(argv[1], ports);
        mp_state me;
        memset(&me, 0, sizeof me);
        int r = mpn_configure("127.0.0.1", port, "Rejoin", 0);
        uint64_t t0 = now_ms();
        while (mpn_status() != MPN_CONNECTED && now_ms() - t0 < 3000) {
            mpn_tick(now_ms(), &me);
            sleep_ms(10);
        }
        int first = mpn_status() == MPN_CONNECTED;
        kill(srv, SIGKILL);
        waitpid(srv, NULL, 0);
        t0 = now_ms();
        while (mpn_status() != MPN_LOST && now_ms() - t0 < GTA3MP_TIMEOUT_MS + 3000) {
            mpn_tick(now_ms(), &me);
            sleep_ms(10);
        }
        int lost = mpn_status() == MPN_LOST;
        for (int i = 0; i < 500; i++) {            /* 5 s without a server: new sockets */
            mpn_tick(now_ms(), &me);
            sleep_ms(10);
        }
        srv = start_server(argv[1], ports);
        t0 = now_ms();
        while (mpn_status() != MPN_CONNECTED && now_ms() - t0 < 8000) {
            mpn_tick(now_ms(), &me);
            sleep_ms(10);
        }
        int back = mpn_status() == MPN_CONNECTED;
        printf("reconnect: configure=%d first=%d lost=%d back=%d\n", r, first, lost, back);
        ok = r == 0 && first && lost && back;
        /* a nick with a forbidden word is refused with its own reason */
        mpn_configure("127.0.0.1", port, "xX_P1dor_Xx", 0);
        t0 = now_ms();
        while (mpn_status() != MPN_DENIED && now_ms() - t0 < 3000) {
            mpn_tick(now_ms(), &me);
            sleep_ms(10);
        }
        int word = mpn_status() == MPN_DENIED && mpn_deny_reason == DENY_NICK_WORD;
        printf("forbidden nick: %s\n", word ? "denied" : "NOT denied");
        ok = ok && word && !mp_nick_bad_word("Rommy") && mp_nick_bad_word("SuKa228");
        mpn_disconnect();
        mpn_tick(now_ms(), NULL);
        kill(srv, SIGTERM);
        waitpid(srv, NULL, 0);
    }
    printf(ok ? "test_net: PASS\n" : "test_net: FAIL\n");
    return ok ? 0 : 1;
}
