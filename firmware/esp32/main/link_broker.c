/*
 * Minimal MQTT 3.1.1 broker for the zone extender link. See link_broker.h.
 *
 * Locking: s_mtx protects the client table and socket writes. Hooks are always called
 * WITHOUT s_mtx held, so they may call lb_publish()/lb_kick() and take other locks.
 */
#include "link_broker.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>

#define CONNECT_TIMEOUT_S 10

typedef struct {
    int fd;                         /* -1 = free */
    bool connected;                 /* CONNECT accepted */
    bool kick;                      /* lb_kick(): drop on the next poll */
    uint32_t ip;                    /* network byte order */
    char id[LB_TOPIC_MAX];
    char prefix[LB_TOPIC_MAX];
    char subs[LB_MAX_SUBS][LB_TOPIC_MAX];
    uint16_t keepalive;
    int64_t last_rx;                /* monotonic ms */
    int64_t opened;
    uint8_t buf[LB_MAX_PACKET];
    size_t len;
} client_t;

static client_t s_cl[LB_MAX_CLIENTS];
static int s_listen = -1;
static lb_hooks_t s_hooks;
static pthread_mutex_t s_mtx = PTHREAD_MUTEX_INITIALIZER;
static int64_t s_auth_block_until;  /* brute-force brake */

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------ encoding */

static size_t put_len(uint8_t *p, size_t n)
{
    size_t i = 0;
    do {
        uint8_t b = n % 128;
        n /= 128;
        if (n) b |= 0x80;
        p[i++] = b;
    } while (n && i < 4);
    return i;
}

static bool send_all(int fd, const uint8_t *p, size_t n)
{
    while (n) {
        ssize_t w = send(fd, p, n, 0);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            return false;
        }
        p += w;
        n -= (size_t)w;
    }
    return true;
}

/* Caller holds s_mtx. */
static void close_client_locked(client_t *c, char id_out[LB_TOPIC_MAX], bool *was_connected, uint32_t *ip)
{
    if (id_out) snprintf(id_out, LB_TOPIC_MAX, "%s", c->id);
    if (was_connected) *was_connected = c->connected;
    if (ip) *ip = c->ip;
    if (c->fd >= 0) close(c->fd);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

static void drop(client_t *c)
{
    char id[LB_TOPIC_MAX];
    bool was;
    uint32_t ip;
    pthread_mutex_lock(&s_mtx);
    close_client_locked(c, id, &was, &ip);
    pthread_mutex_unlock(&s_mtx);
    if (was && s_hooks.on_client) s_hooks.on_client(s_hooks.ctx, id, false, ip);
}

/* ------------------------------------------------------------ topics */

bool lb_topic_match(const char *filter, const char *topic)
{
    while (*filter) {
        if (*filter == '#') return true;
        if (*filter == '+') {
            while (*topic && *topic != '/') topic++;
            filter++;
            continue;
        }
        if (*filter != *topic) return false;
        filter++;
        topic++;
    }
    return *topic == 0;
}

static bool under_prefix(const client_t *c, const char *t)
{
    size_t n = strlen(c->prefix);
    if (strncmp(t, c->prefix, n) != 0) return false;
    /* no wildcards that could escape the prefix: '#'/'+' are only allowed after it */
    for (size_t i = 0; i < n; i++) {
        if (t[i] == '#' || t[i] == '+') return false;
    }
    return true;
}

/* ------------------------------------------------------------ packets */

/* Read a 2-byte length-prefixed string. Returns false on overflow. */
static bool get_str(const uint8_t **p, const uint8_t *end, char *out, size_t out_n)
{
    if (end - *p < 2) return false;
    size_t n = ((size_t)(*p)[0] << 8) | (*p)[1];
    *p += 2;
    if ((size_t)(end - *p) < n) return false;
    if (out) {
        if (n >= out_n) return false;
        memcpy(out, *p, n);
        out[n] = 0;
        if (memchr(out, 0, n)) return false;
    }
    *p += n;
    return true;
}

static bool handle_connect(client_t *c, const uint8_t *p, const uint8_t *end)
{
    char proto[8];
    if (!get_str(&p, end, proto, sizeof(proto))) return false;
    if (end - p < 4) return false;
    uint8_t level = p[0], flags = p[1];
    uint16_t ka = (uint16_t)((p[2] << 8) | p[3]);
    p += 4;
    uint8_t ack[4] = { 0x20, 2, 0, 0 };
    if (!((strcmp(proto, "MQTT") == 0 && level == 4) || (strcmp(proto, "MQIsdp") == 0 && level == 3))) {
        ack[3] = 1;     /* unacceptable protocol version */
        send_all(c->fd, ack, 4);
        return false;
    }
    char id[LB_TOPIC_MAX], user[LB_TOPIC_MAX] = "", pass[LB_TOPIC_MAX] = "";
    if (!get_str(&p, end, id, sizeof(id))) return false;
    if (flags & 0x04) {     /* will: parsed and ignored */
        if (!get_str(&p, end, NULL, 0) || !get_str(&p, end, NULL, 0)) return false;
    }
    if ((flags & 0x80) && !get_str(&p, end, user, sizeof(user))) return false;
    if ((flags & 0x40) && !get_str(&p, end, pass, sizeof(pass))) return false;

    char prefix[LB_TOPIC_MAX] = "";
    int64_t t = now_ms();
    bool ok = id[0] && t >= s_auth_block_until && s_hooks.auth &&
              s_hooks.auth(s_hooks.ctx, id, user, pass, prefix) && prefix[0];
    if (!ok) {
        s_auth_block_until = t + 1000;      /* at most one failed attempt per second */
        ack[3] = 5;     /* not authorized */
        send_all(c->fd, ack, 4);
        return false;
    }
    /* one session per client id: drop an older connection */
    for (int i = 0; i < LB_MAX_CLIENTS; i++) {
        if (&s_cl[i] != c && s_cl[i].fd >= 0 && strcmp(s_cl[i].id, id) == 0) drop(&s_cl[i]);
    }
    pthread_mutex_lock(&s_mtx);
    snprintf(c->id, sizeof(c->id), "%s", id);
    snprintf(c->prefix, sizeof(c->prefix), "%s", prefix);
    c->keepalive = ka;
    c->connected = true;
    bool sent = send_all(c->fd, ack, 4);
    uint32_t ip = c->ip;
    pthread_mutex_unlock(&s_mtx);
    if (!sent) return false;
    if (s_hooks.on_client) s_hooks.on_client(s_hooks.ctx, id, true, ip);
    return true;
}

static int publish_locked(const char *topic, const void *payload, size_t len, const client_t *except)
{
    size_t tl = strlen(topic);
    size_t rem = 2 + tl + len;
    if (rem + 5 > LB_MAX_PACKET) return 0;
    uint8_t pkt[LB_MAX_PACKET];
    pkt[0] = 0x30;
    size_t h = 1 + put_len(pkt + 1, rem);
    pkt[h] = (uint8_t)(tl >> 8);
    pkt[h + 1] = (uint8_t)tl;
    memcpy(pkt + h + 2, topic, tl);
    memcpy(pkt + h + 2 + tl, payload, len);
    int n = 0;
    for (int i = 0; i < LB_MAX_CLIENTS; i++) {
        client_t *c = &s_cl[i];
        if (c->fd < 0 || !c->connected || c == except) continue;
        for (int s = 0; s < LB_MAX_SUBS; s++) {
            if (c->subs[s][0] && lb_topic_match(c->subs[s], topic)) {
                if (send_all(c->fd, pkt, h + rem)) n++;
                break;
            }
        }
    }
    return n;
}

static bool handle_publish(client_t *c, uint8_t hdr, const uint8_t *p, const uint8_t *end)
{
    char topic[LB_TOPIC_MAX + 32];
    if (!get_str(&p, end, topic, sizeof(topic))) return false;
    uint8_t qos = (hdr >> 1) & 3;
    if (qos == 3) return false;
    if (qos) {
        if (end - p < 2) return false;
        uint8_t ack[4] = { 0x40, 2, p[0], p[1] };
        p += 2;
        pthread_mutex_lock(&s_mtx);
        bool ok = send_all(c->fd, ack, 4);
        pthread_mutex_unlock(&s_mtx);
        if (!ok) return false;
        /* QoS 2 is not supported: treated like QoS 1 (PUBACK, at-least-once at most) */
    }
    if (!under_prefix(c, topic) || strchr(topic, '+') || strchr(topic, '#')) {
        return true;    /* outside its namespace: silently dropped (3.1.1 has no NACK) */
    }
    pthread_mutex_lock(&s_mtx);
    publish_locked(topic, p, (size_t)(end - p), c);
    char id[LB_TOPIC_MAX];
    snprintf(id, sizeof(id), "%s", c->id);
    pthread_mutex_unlock(&s_mtx);
    if (s_hooks.on_publish) s_hooks.on_publish(s_hooks.ctx, id, topic, p, (size_t)(end - p));
    return true;
}

static bool handle_subscribe(client_t *c, bool unsub, const uint8_t *p, const uint8_t *end)
{
    if (end - p < 2) return false;
    uint8_t ack[4 + 16] = { unsub ? 0xB0 : 0x90, 0, p[0], p[1] };
    p += 2;
    size_t n = 0;
    pthread_mutex_lock(&s_mtx);
    while (p < end && n < 16) {
        char f[LB_TOPIC_MAX];
        if (!get_str(&p, end, f, sizeof(f))) { pthread_mutex_unlock(&s_mtx); return false; }
        if (unsub) {
            for (int s = 0; s < LB_MAX_SUBS; s++) {
                if (strcmp(c->subs[s], f) == 0) c->subs[s][0] = 0;
            }
            continue;
        }
        if (p >= end) { pthread_mutex_unlock(&s_mtx); return false; }
        p++;    /* requested QoS */
        uint8_t rc = 0x80;
        if (f[0] && under_prefix(c, f)) {
            for (int s = 0; s < LB_MAX_SUBS; s++) {
                if (!c->subs[s][0] || strcmp(c->subs[s], f) == 0) {
                    snprintf(c->subs[s], LB_TOPIC_MAX, "%s", f);
                    rc = 0;     /* granted QoS 0 */
                    break;
                }
            }
        }
        ack[4 + n++] = rc;
    }
    ack[1] = (uint8_t)(2 + n);
    bool ok = send_all(c->fd, ack, 4 + n);
    pthread_mutex_unlock(&s_mtx);
    return ok;
}

/* Returns false to close the connection. */
static bool handle_packet(client_t *c, uint8_t hdr, const uint8_t *p, size_t n)
{
    const uint8_t *end = p + n;
    uint8_t type = hdr >> 4;
    if (!c->connected && type != 1) return false;
    switch (type) {
    case 1: return !c->connected && handle_connect(c, p, end);
    case 3: return handle_publish(c, hdr, p, end);
    case 4: return true;                                /* PUBACK (we never send QoS 1) */
    case 8: return hdr == 0x82 && handle_subscribe(c, false, p, end);
    case 10: return hdr == 0xA2 && handle_subscribe(c, true, p, end);
    case 12: {
        static const uint8_t pong[2] = { 0xD0, 0 };
        pthread_mutex_lock(&s_mtx);
        bool ok = send_all(c->fd, pong, 2);
        pthread_mutex_unlock(&s_mtx);
        return ok;
    }
    case 14: return false;                              /* DISCONNECT */
    default: return false;
    }
}

/* Parse as many whole packets as the buffer holds. Returns false to close. */
static bool process(client_t *c)
{
    for (;;) {
        if (c->len < 2) return true;
        size_t rem = 0, mul = 1, i = 1;
        for (;;) {
            if (i >= c->len) return true;       /* length not complete yet */
            if (i > 4) return false;
            uint8_t b = c->buf[i++];
            rem += (b & 0x7F) * mul;
            mul *= 128;
            if (!(b & 0x80)) break;
        }
        if (i + rem > LB_MAX_PACKET) return false;
        if (c->len < i + rem) return true;
        if (!handle_packet(c, c->buf[0], c->buf + i, rem)) return false;
        if (c->fd < 0) return true;             /* kicked inside a hook */
        memmove(c->buf, c->buf + i + rem, c->len - i - rem);
        c->len -= i + rem;
    }
}

/* ------------------------------------------------------------ API */

int lb_start(uint16_t port, const lb_hooks_t *hooks)
{
    if (s_listen >= 0) return 0;
    s_hooks = *hooks;
    for (int i = 0; i < LB_MAX_CLIENTS; i++) {
        memset(&s_cl[i], 0, sizeof(s_cl[i]));
        s_cl[i].fd = -1;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(fd, 2) < 0) {
        close(fd);
        return -1;
    }
    s_listen = fd;
    return 0;
}

bool lb_running(void)
{
    return s_listen >= 0;
}

void lb_stop(void)
{
    for (int i = 0; i < LB_MAX_CLIENTS; i++) {
        if (s_cl[i].fd >= 0) drop(&s_cl[i]);
    }
    if (s_listen >= 0) close(s_listen);
    s_listen = -1;
}

static void accept_one(void)
{
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    int fd = accept(s_listen, (struct sockaddr *)&from, &fl);
    if (fd < 0) return;
    struct timeval tv = { .tv_sec = 2 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, 1 /* TCP_NODELAY */, &one, sizeof(one));
    pthread_mutex_lock(&s_mtx);
    for (int i = 0; i < LB_MAX_CLIENTS; i++) {
        if (s_cl[i].fd < 0) {
            memset(&s_cl[i], 0, sizeof(s_cl[i]));
            s_cl[i].fd = fd;
            s_cl[i].ip = from.sin_addr.s_addr;
            s_cl[i].opened = s_cl[i].last_rx = now_ms();
            pthread_mutex_unlock(&s_mtx);
            return;
        }
    }
    pthread_mutex_unlock(&s_mtx);
    close(fd);      /* full */
}

void lb_poll(int timeout_ms)
{
    if (s_listen < 0) {
        usleep((useconds_t)timeout_ms * 1000);
        return;
    }
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(s_listen, &rd);
    int maxfd = s_listen;
    for (int i = 0; i < LB_MAX_CLIENTS; i++) {
        if (s_cl[i].fd >= 0) {
            FD_SET(s_cl[i].fd, &rd);
            if (s_cl[i].fd > maxfd) maxfd = s_cl[i].fd;
        }
    }
    struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    int r = select(maxfd + 1, &rd, NULL, NULL, &tv);
    int64_t t = now_ms();
    if (r > 0) {
        if (FD_ISSET(s_listen, &rd)) accept_one();
        for (int i = 0; i < LB_MAX_CLIENTS; i++) {
            client_t *c = &s_cl[i];
            if (c->fd < 0 || !FD_ISSET(c->fd, &rd)) continue;
            ssize_t n = recv(c->fd, c->buf + c->len, sizeof(c->buf) - c->len, 0);
            if (n <= 0) { drop(c); continue; }
            c->len += (size_t)n;
            c->last_rx = t;
            if (!process(c) && c->fd >= 0) drop(c);
        }
    }
    /* timeouts: no CONNECT within 10 s, or silent for 1.5 x keepalive */
    for (int i = 0; i < LB_MAX_CLIENTS; i++) {
        client_t *c = &s_cl[i];
        if (c->fd < 0) continue;
        if (c->kick) drop(c);
        else if (!c->connected && t - c->opened > CONNECT_TIMEOUT_S * 1000) drop(c);
        else if (c->connected && c->keepalive && t - c->last_rx > (int64_t)c->keepalive * 1500) drop(c);
    }
}

int lb_publish(const char *topic, const void *payload, size_t len)
{
    pthread_mutex_lock(&s_mtx);
    int n = publish_locked(topic, payload, len, NULL);
    pthread_mutex_unlock(&s_mtx);
    return n;
}

void lb_kick(const char *client_id)
{
    pthread_mutex_lock(&s_mtx);
    for (int i = 0; i < LB_MAX_CLIENTS; i++) {
        if (s_cl[i].fd >= 0 && strcmp(s_cl[i].id, client_id) == 0) s_cl[i].kick = true;
    }
    pthread_mutex_unlock(&s_mtx);
}
