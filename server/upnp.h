/*
 * Minimal UPnP IGD client: finds the router (SSDP), opens/closes a UDP port
 * mapping (AddPortMapping/DeletePortMapping) and asks for the external IP.
 * Plus helpers to find the LAN address and the public address (HTTP).
 */
#ifndef GTA3MP_UPNP_H
#define GTA3MP_UPNP_H

typedef struct {
    char control_url[640];   /* absolute http://host:port/path */
    char service_type[96];
    char local_ip[46];       /* our address as seen by the router */
    char external_ip[46];
    int  mapped_port;        /* 0 if no mapping was created */
} upnp_t;

/* Discover the router and map UDP `port`. Returns 0 on success.
 * `err` receives a short human-readable reason on failure. */
int  upnp_open_port(upnp_t *u, int port, const char *descr, char *err, int errcap);
void upnp_close_port(upnp_t *u);

/* Primary LAN IPv4 address of this machine ("" if unknown). */
void net_lan_ip(char *out, int cap);

/* Public IPv4 address via http://api.ipify.org ("" on failure). */
void net_public_ip(char *out, int cap);

/* 1 if the IPv4 address is private / CGNAT (not reachable from the internet). */
int  net_ip_is_private(const char *ip);
/* plain-HTTP GET; returns the status (or < 0), the body in `body` */
int  net_http_get(const char *url, char *body, int cap);

#endif
