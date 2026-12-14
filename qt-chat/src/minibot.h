/* minibot - runs a miniPython bot script for the chat client.
 * Plain C so it can include the miniPython implementation; the Qt side talks to it
 * through these few functions and the host callbacks. One bot per process. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

typedef struct MiniBotHost {
    void *ctx;
    void        (*print)(void *ctx, const char *text);
    void        (*send)(void *ctx, const char *target, const char *text);  /* target NULL = reply */
    void        (*set_away)(void *ctx, int away);
    int         (*is_away)(void *ctx);
    const char *(*my_nick)(void *ctx);
    const char *(*current_channel)(void *ctx);
} MiniBotHost;

/* Load (or reload) a script. 0 = ok, -1 = error (see minibot_error()). */
int  minibot_start(const MiniBotHost *host, const char *script);
/* Call on_message(channel, nick, text). 0 = ok or no handler, -1 = script error. */
int  minibot_on_message(const char *channel, const char *nick, const char *text);
void minibot_stop(void);
int  minibot_running(void);
int  minibot_has_handler(void);
const char *minibot_error(void);

#ifdef __cplusplus
}
#endif
