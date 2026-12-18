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
    int         (*fetch)(void *ctx, const char *url, const char *handler);   /* >0 request id, else -1 (see error) */
    int         (*run)(void *ctx, const char *cmd, const char *handler);     /* system command; >0 id, else -1 */
} MiniBotHost;

/* Load (or reload) a script. 0 = ok, -1 = error (see minibot_error()). */
int  minibot_start(const MiniBotHost *host, const char *script);
/* Call on_message(channel, nick, text). 0 = ok or no handler, -1 = script error. */
int  minibot_on_message(const char *channel, const char *nick, const char *text);
/* Call a script function fn(a, b, c) with (str, int, str) - used for fetch() results.
   0 = ok, 1 = no such function, -1 = script error. */
int  minibot_call(const char *fn, const char *a, long long b, const char *c);
/* The host sets this when its fetch callback refuses a request (shown as the script error). */
void minibot_set_error(const char *msg);
void minibot_stop(void);
int  minibot_running(void);
int  minibot_has_handler(void);
const char *minibot_error(void);

#ifdef __cplusplus
}
#endif
