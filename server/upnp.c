/* Minimal UPnP IGD client + address helpers. See upnp.h. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "upnp.h"
#include "platform.h"

#include <ctype.h>
#include <stdlib.h>

#define HTTP_MAX (64 * 1024)

/* ---- small string helpers -------------------------------------------- */
static const char *stristr(const char *h, const char *n)
{
    size_t nl = strlen(n);
    for (; *h; h++) {
        size_t i = 0;
        while (i < nl && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)n[i]))
            i++;
        if (i == nl)
            return h;
    }
    return NULL;
}

/* copy text between <tag> and </tag> (first occurrence after `from`) */
static int xml_get(const char *from, const char *tag, char *out, int cap)
{
    char open[64], close[64];
    snprintf(open, sizeof open, "<%s>", tag);
    snprintf(close, sizeof close, "</%s>", tag);
    const char *a = stristr(from, open), *b;
    if (!a)
        return -1;
    a += strlen(open);
    b = stristr(a, close);
    if (!b)
        return -1;
    int n = (int)(b - a);
    while (n > 0 && isspace((unsigned char)*a)) {
        a++;
        n--;
    }
    while (n > 0 && isspace((unsigned char)a[n - 1]))
        n--;
    if (n >= cap)
        n = cap - 1;
    memcpy(out, a, (size_t)n);
    out[n] = 0;
    return 0;
}

/* split http://host[:port]/path */
static int parse_url(const char *url, char *host, int hcap, int *port, char *path, int pcap)
{
    if (strncmp(url, "http://", 7) != 0)
        return -1;
    const char *h = url + 7, *e = h;
    while (*e && *e != ':' && *e != '/')
        e++;
    int hl = (int)(e - h);
    if (hl <= 0 || hl >= hcap)
        return -1;
    memcpy(host, h, (size_t)hl);
    host[hl] = 0;
    *port = 80;
    if (*e == ':') {
        *port = atoi(e + 1);
        while (*e && *e != '/')
            e++;
    }
    snprintf(path, (size_t)pcap, "%s", *e ? e : "/");
    return 0;
}

/* ---- HTTP over TCP (blocking with timeouts) ---------------------------- */
static int http_request(const char *url, const char *method, const char *soap_action,
                        const char *body, char *resp, int rcap, char *local_ip, int lcap)
{
    char host[128], path[400];
    int port;
    if (parse_url(url, host, sizeof host, &port, path, sizeof path) != 0)
        return -1;

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char ps[8];
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res)
        return -1;
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == SOCK_INVALID) {
        freeaddrinfo(res);
        return -1;
    }
    sock_timeouts(s, 3000);
    int rc = connect(s, res->ai_addr, (socklen_t_)res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0) {
        sock_close(s);
        return -1;
    }
    if (local_ip) {
        struct sockaddr_in me;
        socklen_t_ ml = sizeof me;
        if (getsockname(s, (struct sockaddr *)&me, &ml) == 0)
            inet_ntop(AF_INET, &me.sin_addr, local_ip, (socklen_t_)lcap);
    }

    char *req = malloc(HTTP_MAX);
    if (!req) {
        sock_close(s);
        return -1;
    }
    int bl = body ? (int)strlen(body) : 0;
    int n = snprintf(req, HTTP_MAX,
                     "%s %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\nUser-Agent: GTA3MP\r\n",
                     method, path, host, port);
    if (soap_action)
        n += snprintf(req + n, HTTP_MAX - n,
                      "Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"%s\"\r\n",
                      soap_action);
    if (body)
        n += snprintf(req + n, HTTP_MAX - n, "Content-Length: %d\r\n", bl);
    n += snprintf(req + n, HTTP_MAX - n, "\r\n%s", body ? body : "");
    int sent = 0;
    while (sent < n) {
        int k = (int)send(s, req + sent, n - sent, 0);
        if (k <= 0)
            break;
        sent += k;
    }
    free(req);
    int got = 0;
    for (;;) {
        if (got >= rcap - 1)
            break;
        int k = (int)recv(s, resp + got, rcap - 1 - got, 0);
        if (k <= 0)
            break;
        got += k;
    }
    resp[got] = 0;
    sock_close(s);
    if (got < 12 || strncmp(resp, "HTTP/1.", 7) != 0)
        return -1;
    return atoi(resp + 9);          /* status code */
}

/* ---- SSDP discovery ----------------------------------------------------- */
static int ssdp_find(char *location, int cap)
{
    const char *env = getenv("GTA3MP_UPNP_LOCATION");     /* tests / manual override */
    if (env && *env) {
        snprintf(location, (size_t)cap, "%s", env);
        return 0;
    }
    static const char *targets[] = {
        "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
        "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
        "urn:schemas-upnp-org:service:WANIPConnection:1",
        "urn:schemas-upnp-org:service:WANPPPConnection:1",
    };
    sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == SOCK_INVALID)
        return -1;
    struct sockaddr_in mc;
    memset(&mc, 0, sizeof mc);
    mc.sin_family = AF_INET;
    mc.sin_port = htons(1900);
    inet_pton(AF_INET, "239.255.255.250", &mc.sin_addr);
    int found = -1;
    for (int round = 0; round < 2 && found != 0; round++) {
        for (size_t t = 0; t < sizeof targets / sizeof *targets; t++) {
            char msg[300];
            int n = snprintf(msg, sizeof msg,
                             "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
                             "MAN: \"ssdp:discover\"\r\nMX: 2\r\nST: %s\r\n\r\n",
                             targets[t]);
            sendto(s, msg, n, 0, (struct sockaddr *)&mc, sizeof mc);
        }
        uint64_t until = now_ms() + 2500;
        while (now_ms() < until) {
            if (sock_wait(s, 200) <= 0)
                continue;
            char buf[2048];
            int k = (int)recv(s, buf, sizeof buf - 1, 0);
            if (k <= 0)
                continue;
            buf[k] = 0;
            const char *l = stristr(buf, "\nLOCATION:");
            if (!l)
                continue;
            l += 10;
            while (*l == ' ')
                l++;
            int i = 0;
            while (l[i] && l[i] != '\r' && l[i] != '\n' && i < cap - 1) {
                location[i] = l[i];
                i++;
            }
            location[i] = 0;
            found = 0;
            break;
        }
    }
    sock_close(s);
    return found;
}

static const char *SERVICES[] = {
    "urn:schemas-upnp-org:service:WANIPConnection:2",
    "urn:schemas-upnp-org:service:WANIPConnection:1",
    "urn:schemas-upnp-org:service:WANPPPConnection:1",
};

static int find_control_url(const char *location, const char *xml, upnp_t *u)
{
    for (size_t i = 0; i < sizeof SERVICES / sizeof *SERVICES; i++) {
        const char *p = stristr(xml, SERVICES[i]);
        if (!p)
            continue;
        char ctl[400];
        if (xml_get(p, "controlURL", ctl, sizeof ctl) != 0)
            continue;
        snprintf(u->service_type, sizeof u->service_type, "%s", SERVICES[i]);
        if (strncmp(ctl, "http://", 7) == 0) {
            snprintf(u->control_url, sizeof u->control_url, "%s", ctl);
        } else {
            char base[256], host[128], path[400];
            int port;
            if (xml_get(xml, "URLBase", base, sizeof base) == 0 && strncmp(base, "http://", 7) == 0)
                location = base;
            if (parse_url(location, host, sizeof host, &port, path, sizeof path) != 0)
                return -1;
            snprintf(u->control_url, sizeof u->control_url, "http://%s:%d%s%s", host, port,
                     ctl[0] == '/' ? "" : "/", ctl);
        }
        return 0;
    }
    return -1;
}

static int soap(upnp_t *u, const char *action, const char *args, char *resp, int rcap)
{
    char body[2048], sa[200];
    snprintf(body, sizeof body,
             "<?xml version=\"1.0\"?>\r\n"
             "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
             "<s:Body><u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>\r\n",
             action, u->service_type, args, action);
    snprintf(sa, sizeof sa, "%s#%s", u->service_type, action);
    return http_request(u->control_url, "POST", sa, body, resp, rcap, NULL, 0);
}

int upnp_open_port(upnp_t *u, int port, const char *descr, char *err, int errcap)
{
    memset(u, 0, sizeof *u);
    char location[512];
    if (ssdp_find(location, sizeof location) != 0) {
        snprintf(err, (size_t)errcap, "роутер с UPnP не найден (UPnP выключен или его нет)");
        return -1;
    }
    char *resp = malloc(HTTP_MAX);
    if (!resp)
        return -1;
    int st = http_request(location, "GET", NULL, NULL, resp, HTTP_MAX, u->local_ip,
                          sizeof u->local_ip);
    if (st != 200 || find_control_url(location, resp, u) != 0) {
        snprintf(err, (size_t)errcap, "роутер ответил, но не поддерживает проброс портов");
        free(resp);
        return -1;
    }

    if (soap(u, "GetExternalIPAddress", "", resp, HTTP_MAX) == 200)
        xml_get(resp, "NewExternalIPAddress", u->external_ip, sizeof u->external_ip);

    static const int leases[] = {0, 86400};   /* some routers accept only one of them */
    for (int i = 0; i < 2; i++) {
        char args[700];
        snprintf(args, sizeof args,
                 "<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort>"
                 "<NewProtocol>UDP</NewProtocol><NewInternalPort>%d</NewInternalPort>"
                 "<NewInternalClient>%s</NewInternalClient><NewEnabled>1</NewEnabled>"
                 "<NewPortMappingDescription>%s</NewPortMappingDescription>"
                 "<NewLeaseDuration>%d</NewLeaseDuration>",
                 port, port, u->local_ip, descr, leases[i]);
        st = soap(u, "AddPortMapping", args, resp, HTTP_MAX);
        if (st == 200) {
            u->mapped_port = port;
            free(resp);
            return 0;
        }
    }
    char code[16] = "";
    xml_get(resp, "errorCode", code, sizeof code);
    if (!strcmp(code, "718"))
        snprintf(err, (size_t)errcap, "порт %d на роутере уже занят другим устройством", port);
    else
        snprintf(err, (size_t)errcap, "роутер отказал в пробросе порта (HTTP %d, код %s)", st,
                 code[0] ? code : "-");
    free(resp);
    return -1;
}

void upnp_close_port(upnp_t *u)
{
    if (!u->mapped_port)
        return;
    char args[300], *resp = malloc(8192);
    if (!resp)
        return;
    snprintf(args, sizeof args,
             "<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort>"
             "<NewProtocol>UDP</NewProtocol>",
             u->mapped_port);
    soap(u, "DeletePortMapping", args, resp, 8192);
    free(resp);
    u->mapped_port = 0;
}

/* ---- address helpers ------------------------------------------------------ */
void net_lan_ip(char *out, int cap)
{
    out[0] = 0;
    /* a connected UDP socket picks the outgoing interface; nothing is sent */
    sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == SOCK_INVALID)
        return;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &a.sin_addr);
    if (connect(s, (struct sockaddr *)&a, sizeof a) == 0) {
        struct sockaddr_in me;
        socklen_t_ ml = sizeof me;
        if (getsockname(s, (struct sockaddr *)&me, &ml) == 0)
            inet_ntop(AF_INET, &me.sin_addr, out, (socklen_t_)cap);
    }
    sock_close(s);
}

void net_public_ip(char *out, int cap)
{
    out[0] = 0;
    const char *url = getenv("GTA3MP_PUBLIC_IP_URL");
    char *resp = malloc(4096);
    if (!resp)
        return;
    if (http_request(url && *url ? url : "http://api.ipify.org/", "GET", NULL, NULL, resp, 4096,
                     NULL, 0) == 200) {
        const char *b = strstr(resp, "\r\n\r\n");
        if (b) {
            b += 4;
            int i = 0;
            while ((isdigit((unsigned char)b[i]) || b[i] == '.') && i < cap - 1) {
                out[i] = b[i];
                i++;
            }
            out[i] = 0;
        }
    }
    free(resp);
}

int net_http_get(const char *url, char *body, int cap)
{
    char *resp = malloc(4096);
    if (!resp)
        return -1;
    int st = http_request(url, "GET", NULL, NULL, resp, 4096, NULL, 0);
    body[0] = 0;
    const char *b = strstr(resp, "\r\n\r\n");
    if (st > 0 && b)
        snprintf(body, (size_t)cap, "%s", b + 4);
    free(resp);
    return st;
}

int net_ip_is_private(const char *ip)
{
    unsigned a, b, c, d;
    if (sscanf(ip, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
        return 1;
    return a == 10 || a == 127 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) ||
           (a == 100 && b >= 64 && b <= 127) || (a == 169 && b == 254) || a == 0;
}
