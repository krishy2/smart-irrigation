/*
 * Minimal MQTT 3.1.1 broker for the master <-> zone extender link (docs/LINK.md).
 *
 * Deliberately small: QoS 0 delivery (QoS 1 publishes are acknowledged and delivered as QoS 0),
 * no retained messages, no wills, no persistent sessions. Every client must authenticate; the
 * auth callback returns a topic prefix and the client may only publish and subscribe below it.
 *
 * Portable (BSD sockets + pthreads), so it is unit-tested on a PC (firmware/esp32/test/).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LB_MAX_CLIENTS 4
#define LB_MAX_SUBS 4
#define LB_MAX_PACKET 2048
#define LB_TOPIC_MAX 64

typedef struct {
    /* Accept or reject a CONNECT. On accept, write the allowed topic prefix (e.g. "evapo/link/a1b2c3/"). */
    bool (*auth)(void *ctx, const char *client_id, const char *user, const char *pass, char prefix[LB_TOPIC_MAX]);
    /* A client published (topic already checked against its prefix). */
    void (*on_publish)(void *ctx, const char *client_id, const char *topic, const uint8_t *payload, size_t len);
    /* Client connected (after CONNACK) or went away (any reason). */
    void (*on_client)(void *ctx, const char *client_id, bool connected, uint32_t ip);
    void *ctx;
} lb_hooks_t;

/* Open the listening socket. Returns 0 or -1. */
int lb_start(uint16_t port, const lb_hooks_t *hooks);
/* Run the socket loop for up to timeout_ms. Call repeatedly from one task. */
void lb_poll(int timeout_ms);
/* Close every connection and the listening socket. Call from the polling task. */
void lb_stop(void);
/* Publish to all subscribed clients (thread safe). Returns the number of clients it was sent to. */
int lb_publish(const char *topic, const void *payload, size_t len);
/* Drop a client on the next poll (e.g. extender removed). Thread safe. */
void lb_kick(const char *client_id);
bool lb_running(void);
/* MQTT topic filter match (+ and #). */
bool lb_topic_match(const char *filter, const char *topic);

#ifdef __cplusplus
}
#endif
