/*
 * RP game mode integration test: real server + Lua game mode (copied into a
 * temp dir by run_tests.py) and a client built on shared/mpnet.c.
 *
 *   test_rp <server binary> <game mode dir>
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../shared/mpnet.h"
#include "../shared/reliable.h"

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

/* what the client received */
static int last_dialog = -1, last_style, dialogs_seen;
static char last_dialog_text[1200];
static int32_t money = -1;
static int markers[512], marker_color[512];
static int gametexts;
static int pos_set;
static int skin = -1;
static int weapons_reset, weapon_given[16];
static int dealer_n = -1, car_model, car_warp, cars_spawned;

static void on_rpc(const uint8_t *d, size_t n)
{
    rpc_r r;
    rpc_rinit(&r, d, n);
    switch (d[0]) {
    case RPC_S_DIALOG:
        last_dialog = rpc_ru16(&r);
        last_style = rpc_ru8(&r);
        rpc_rstr(&r);
        snprintf(last_dialog_text, sizeof last_dialog_text, "%s", rpc_rstr(&r));
        dialogs_seen++;
        break;
    case RPC_S_MONEY:
        money = rpc_ri32(&r);
        break;
    case RPC_S_MARKER: {
        int id = rpc_ru16(&r);
        rpc_rf32(&r); rpc_rf32(&r); rpc_rf32(&r); rpc_rf32(&r);
        int color = rpc_ru8(&r);
        if (id < 512) { markers[id] = 1; marker_color[id] = color; }
        break;
    }
    case RPC_S_MARKER_DEL: {
        int id = rpc_ru16(&r);
        if (id < 512) markers[id] = 0;
        break;
    }
    case RPC_S_GAMETEXT:
        gametexts++;
        break;
    case RPC_S_POS:
        pos_set++;
        break;
    case RPC_S_SKIN:
        skin = rpc_ru16(&r);
        break;
    case RPC_S_DEALER:
        rpc_ru16(&r);
        for (int i = 0; i < 7; i++) rpc_rf32(&r);
        dealer_n = rpc_ru8(&r);
        break;
    case RPC_S_SPAWN_CAR:
        car_model = rpc_ru16(&r);
        for (int i = 0; i < 4; i++) rpc_rf32(&r);
        rpc_ru8(&r); rpc_ru8(&r);
        car_warp = rpc_ru8(&r);
        cars_spawned++;
        break;
    case RPC_S_RESET_WEAPONS:
        weapons_reset++;
        memset(weapon_given, 0, sizeof weapon_given);
        break;
    case RPC_S_WEAPON: {
        int w = rpc_ru8(&r), a = rpc_ru16(&r);
        if (w < 16) weapon_given[w] += a;
        break;
    }
    }
}

static mp_state me;

static void pump(int ms)
{
    uint64_t t0 = now_ms();
    do {
        mpn_tick(now_ms(), &me);
        sleep_ms(5);
    } while (now_ms() - t0 < (uint64_t)ms);
}

static int chat_has(const char *s)
{
    for (int k = 0; k < mpn_chat_count; k++)
        if (strstr(mpn_chat[k].text, s))
            return 1;
    return 0;
}

static void answer(int dialog, int button, int item, const char *text)
{
    rpc_w w;
    rpc_begin(&w, RPC_C_DIALOG);
    rpc_u16(&w, (uint16_t)dialog);
    rpc_u8(&w, (uint8_t)button);
    rpc_i16(&w, (int16_t)item);
    rpc_str(&w, text);
    mpn_send_rpc(w.buf, w.n);
}

static void marker(int id, int in)
{
    rpc_w w;
    rpc_begin(&w, in ? RPC_C_MARKER_IN : RPC_C_MARKER_OUT);
    rpc_u16(&w, (uint16_t)id);
    mpn_send_rpc(w.buf, w.n);
}

#define WAIT(cond, ms) do { uint64_t _t = now_ms(); \
        while (!(cond) && now_ms() - _t < (ms)) pump(20); } while (0)
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "CHECK failed line %d: %s (dialog %d, money %d)\n", \
        __LINE__, #c, last_dialog, money); fail = 1; goto out; } } while (0)

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    srand((unsigned)getpid());
    int port = 20000 + rand() % 20000, fail = 0;
    char ports[16];
    snprintf(ports, sizeof ports, "%d", port);
    int pipefd[2];
    char srvbin[4096];
    if (pipe(pipefd) != 0 || !realpath(argv[1], srvbin))
        return 2;
    pid_t srv = fork();
    if (srv == 0) {
        dup2(pipefd[0], 0);
        close(pipefd[1]);
        if (chdir(argv[2]) != 0)
            _exit(126);
        if (!getenv("VERBOSE") && !freopen("/dev/null", "w", stdout))
            _exit(126);
        execl(srvbin, srvbin, "-p", ports, "-noip", "-script", "main.lua", (char *)NULL);
        _exit(127);
    }
    close(pipefd[0]);
    FILE *console = fdopen(pipefd[1], "w");
    sleep_ms(500);

    mpn_rpc_cb = on_rpc;
    me.pos[0] = 1144; me.pos[1] = -596; me.pos[2] = 14; me.health = 100;

    /* ---- register ---- */
    mpn_configure("127.0.0.1", port, "Tester", 0);
    WAIT(last_dialog == 2, 3000);
    CHECK(mpn_status() == MPN_CONNECTED && last_dialog == 2 && last_style == DIALOG_PASSWORD);
    answer(2, 1, -1, "secret1");
    WAIT(money == 500, 3000);
    CHECK(money == 500);
    WAIT(chat_has("Аккаунт создан"), 2000);
    CHECK(chat_has("Аккаунт создан") && gametexts >= 1);
    int nm = 0;
    for (int i = 0; i < 400; i++)
        nm += markers[i];
    CHECK(nm == 1 + 10 + 6 + 3 + 1);              /* job, houses, businesses, gangs, showroom */
    CHECK(skin >= 1 && skin <= 4);                /* a cheap starter skin, never Claude */
    printf("  register + markers: OK\n");

    /* ---- commands ---- */
    mpn_send_chat("/stats");
    WAIT(last_dialog == 11, 2000);
    CHECK(last_dialog == 11 && strstr(last_dialog_text, "$500"));
    mpn_send_chat("/nosuchcmd");
    WAIT(chat_has("Неизвестная команда"), 2000);
    CHECK(chat_has("Неизвестная команда"));
    mpn_send_chat("hello all");
    WAIT(chat_has("Tester[0]: hello all"), 2000);
    CHECK(chat_has("Tester[0]: hello all"));
    printf("  commands + chat: OK\n");

    /* ---- house: no money, then admin money, then buy ---- */
    last_dialog = -1;
    marker(101, 1);
    WAIT(last_dialog == 20, 2000);
    CHECK(last_dialog == 20);
    answer(20, 1, 1, "");                    /* "Купить" */
    WAIT(chat_has("Недостаточно денег"), 2000);
    CHECK(chat_has("Недостаточно денег"));
    marker(101, 0);
    fprintf(console, "makeadmin Tester 3\n");
    fflush(console);
    sleep_ms(300);
    mpn_send_chat("/givemoney 0 100000");
    WAIT(money == 100500, 2000);
    CHECK(money == 100500);
    last_dialog = -1;
    marker(101, 1);
    WAIT(last_dialog == 20, 2000);
    answer(20, 1, 1, "");
    WAIT(money == 85500, 2000);
    CHECK(money == 85500 && marker_color[101] == 2);
    last_dialog = -1;
    marker(101, 0);
    marker(101, 1);
    WAIT(last_dialog == 21, 2000);
    CHECK(last_dialog == 21);                    /* owner menu */
    answer(21, 1, 0, "");                        /* "Войти" */
    WAIT(markers[402] && markers[403], 2000);
    CHECK(markers[402] && markers[403]);         /* interior exit + wardrobe/bed */
    marker(402, 1);                              /* walk out */
    WAIT(!markers[402], 2000);
    CHECK(!markers[402]);
    marker(402, 0);
    marker(101, 0);
    printf("  house purchase + interior: OK\n");

    /* ---- business shop ---- */
    last_dialog = -1;
    marker(202, 1);                              /* Toni's restaurant, no owner */
    WAIT(last_dialog == 30, 2000);
    answer(30, 1, 0, "");                        /* shop */
    WAIT(last_dialog == 32, 2000);
    answer(32, 1, 0, "");                        /* lunch $40 */
    WAIT(money == 85460, 2000);
    CHECK(money == 85460);
    marker(202, 0);
    printf("  business shop: OK\n");

    /* ---- clothes shop: Claude is the last (most expensive) item ---- */
    mpn_send_chat("/givemoney 0 2000000");
    WAIT(money == 2085460, 2000);
    CHECK(money == 2085460);
    last_dialog = -1;
    marker(206, 1);
    WAIT(last_dialog == 30, 2000);           /* shop for sale: "Магазин / Купить бизнес / Информация" */
    answer(30, 1, 0, "");
    WAIT(last_dialog == 73, 2000);           /* categories */
    CHECK(last_dialog == 73 && strstr(last_dialog_text, "Легенды"));
    answer(73, 1, 4, "");                    /* legends */
    WAIT(last_dialog == 70, 2000);
    CHECK(last_dialog == 70 && strstr(last_dialog_text, "Клод") && strstr(last_dialog_text, "Асука"));
    int n_items = 1;
    for (const char *q = last_dialog_text; *q; q++) n_items += *q == '\n';
    answer(70, 1, n_items - 1, "");
    WAIT(last_dialog == 71, 2000);
    answer(71, 1, -1, "");
    WAIT(skin == 0, 2000);
    CHECK(skin == 0 && money == 1085460);
    marker(206, 0);
    printf("  clothes shop (Claude $1 000 000): OK\n");

    /* ---- courier job ---- */
    last_dialog = -1;
    marker(50, 1);
    WAIT(last_dialog == 50, 2000);
    answer(50, 1, 0, "");
    WAIT(markers[400], 2000);
    CHECK(markers[400]);
    int32_t before = money;
    marker(400, 1);
    WAIT(money > before, 2000);
    CHECK(money > before);
    printf("  courier delivery: OK (+%d)\n", money - before);
    marker(50, 0);

    /* ---- gang ---- */
    last_dialog = -1;
    marker(302, 1);                              /* Triads */
    WAIT(last_dialog == 40, 2000);
    answer(40, 1, -1, "");
    WAIT(chat_has("вступил в Триады"), 2000);
    CHECK(chat_has("вступил в Триады"));
    mpn_send_chat("/f test");
    WAIT(chat_has("[Триады] Новичок Tester: test"), 2000);
    CHECK(chat_has("[Триады] Новичок Tester: test"));
    printf("  gang: OK\n");

    /* ---- DM: death drops 10% of the money and half of the ammo ---- */
    {
        int32_t m0 = money;
        rpc_w w;
        rpc_begin(&w, RPC_C_DEATH);
        rpc_u8(&w, 0xFF);                        /* nobody */
        rpc_u8(&w, 0xFF);
        rpc_u8(&w, 1);
        rpc_u8(&w, 2);                           /* pistol, 40 rounds */
        rpc_u16(&w, 40);
        mpn_send_rpc(w.buf, w.n);
        WAIT(markers[350], 2000);
        CHECK(markers[350] && money == m0 - m0 / 10);
        CHECK(weapons_reset == 1 && weapon_given[2] == 20);   /* half stays */
        CHECK(chat_has("погиб"));
        marker(350, 1);                          /* pick it up */
        WAIT(!markers[350], 2000);
        CHECK(!markers[350] && money == m0 && weapon_given[2] == 40);
        mpn_send_chat("/top");
        last_dialog = -1;
        WAIT(last_dialog == 99, 2000);
        CHECK(last_dialog == 99);
        printf("  DM death drop + pickup + /top: OK\n");
    }

    /* ---- showroom + own cars ---- */
    {
        int32_t m0 = money;
        marker(60, 1);
        WAIT(dealer_n > 0, 2000);
        CHECK(dealer_n == 19);
        answer(90, 1, 5, "");                    /* Kuruma, $15 000 */
        WAIT(cars_spawned == 1, 2000);
        CHECK(cars_spawned == 1 && car_model == 111 && car_warp == 1 && money == m0 - 15000);
        marker(60, 0);
        mpn_send_chat("/car");
        last_dialog = -1;
        WAIT(last_dialog == 91, 2000);
        CHECK(last_dialog == 91);
        answer(91, 1, 0, "");                    /* call it */
        WAIT(cars_spawned == 2, 2000);
        CHECK(cars_spawned == 2 && car_model == 111 && car_warp == 0);
        printf("  car showroom + own car: OK\n");
        mpn_send_chat("/admin");                 /* level 3 admin: the panel is the owner's */
        WAIT(chat_has("Недостаточно прав"), 2000);
        CHECK(chat_has("Недостаточно прав"));
        fprintf(console, "makeadmin Tester 4\n");
        fflush(console);
        pump(300);
        last_dialog = -1;
        mpn_send_chat("/admin");
        WAIT(last_dialog == 92, 2000);
        CHECK(last_dialog == 92);
        answer(92, 1, 0, "");                    /* first player: itself */
        WAIT(last_dialog == 93, 2000);
        CHECK(last_dialog == 93);
        CHECK(!chat_has("Античит"));
        printf("  admin panel: OK\n");
        int32_t m1 = money;
        int cs = cars_spawned;
        fprintf(console, "give Tester money 777\n");
        fprintf(console, "give 0 car Infernus\n");
        fflush(console);
        WAIT(money == m1 + 777 && cars_spawned == cs + 1, 3000);
        CHECK(money == m1 + 777 && cars_spawned == cs + 1 && car_model == 101);
        printf("  console /give money + car: OK\n");
    }

    /* ---- PayDay: +100 gang salary -50 house tax ---- */
    before = money;
    fprintf(console, "payday\n");
    fflush(console);
    WAIT(money == before + 50, 2000);
    CHECK(money == before + 50);
    printf("  payday: OK\n");

    /* ---- reconnect: login with a wrong, then the right password ---- */
    int32_t saved = money;
    mpn_disconnect();
    pump(500);
    money = -1;
    pos_set = 0;
    last_dialog = -1;
    mpn_configure("127.0.0.1", port, "Tester", 0);
    WAIT(last_dialog == 1, 3000);
    CHECK(last_dialog == 1);
    answer(1, 1, -1, "wrong");
    last_dialog = -1;
    WAIT(last_dialog == 1, 3000);            /* asked again, not kicked */
    CHECK(mpn_status() == MPN_CONNECTED);
    CHECK(chat_has("Неверный пароль"));
    answer(1, 1, -1, "secret1");
    WAIT(money == saved, 2000);
    CHECK(money == saved && skin == 0);      /* bought skin is remembered */
    WAIT(pos_set > 0, 2000);
    CHECK(pos_set > 0);                      /* back where the player left */
    printf("  login + persistence: OK\n");

    fprintf(console, "save\n");
    fflush(console);
    sleep_ms(300);
    {
        char path[600];
        snprintf(path, sizeof path, "%s/data/accounts.lua", argv[2]);
        FILE *f = fopen(path, "r");
        CHECK(f);
        char buf[4096] = {0};
        size_t rn = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[rn] = 0;
        CHECK(strstr(buf, "Tester") && !strstr(buf, "secret1"));    /* password is hashed */
    }
    printf("  saved data: OK\n");

out:
    fprintf(console, "/quit\n");
    fflush(console);
    int st;
    for (int i = 0; i < 50 && waitpid(srv, &st, WNOHANG) == 0; i++)
        sleep_ms(100);
    kill(srv, SIGKILL);
    waitpid(srv, NULL, 0);
    printf(fail ? "test_rp: FAIL\n" : "test_rp: PASS\n");
    return fail;
}
