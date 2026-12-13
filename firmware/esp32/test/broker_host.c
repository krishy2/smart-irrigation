/* PC harness for link_broker.c: auth "ext-<id>" / "secret" -> prefix "evapo/link/<id>/".
 * Echoes each publish back as "<prefix>echo" so test_link_broker.py can check delivery. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "link_broker.h"

static bool auth(void *ctx, const char *id, const char *user, const char *pass, char prefix[LB_TOPIC_MAX])
{
    (void)ctx;
    if (strncmp(user, "ext-", 4) != 0 || strcmp(id, user) != 0 || strcmp(pass, "secret") != 0) return false;
    snprintf(prefix, LB_TOPIC_MAX, "evapo/link/%s/", user + 4);
    return true;
}

static void on_pub(void *ctx, const char *id, const char *topic, const uint8_t *p, size_t n)
{
    (void)ctx;
    printf("PUB %s %s %.*s\n", id, topic, (int)n, (const char *)p);
    fflush(stdout);
    char t[LB_TOPIC_MAX + 8];
    snprintf(t, sizeof(t), "evapo/link/%s/echo", id + 4);
    if (!strstr(topic, "/echo")) lb_publish(t, p, n);
    if (strstr(topic, "/kickme")) lb_kick(id);
}

static void on_client(void *ctx, const char *id, bool up, uint32_t ip)
{
    (void)ctx; (void)ip;
    printf("%s %s\n", up ? "UP" : "DOWN", id);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    lb_hooks_t h = { auth, on_pub, on_client, NULL };
    if (lb_start((uint16_t)atoi(argc > 1 ? argv[1] : "18840"), &h)) { perror("start"); return 1; }
    for (;;) lb_poll(200);
}
