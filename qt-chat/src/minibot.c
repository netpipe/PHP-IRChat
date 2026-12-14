#define MINI_PY_IMPLEMENTATION
#include "../third_party/miniPython/miniPython.h"
#include "minibot.h"
#include <string.h>

/* Guard rails: a script can't hang or crash the chat. */
#define BOT_STEPS_LOAD    200000   /* statements + calls allowed while loading the script */
#define BOT_STEPS_MESSAGE 100000   /* ... per on_message() call */
#define BOT_MAX_DEPTH     100      /* nested function calls */

static MiniBotHost g_host;
static int g_running = 0;
static char g_err[1100];

static const char *str_arg(PyObject *args, int i) {
    PyObject *o = PyMini_GetArg(args, i);
    return (o && PyMini_IsString(o)) ? PyUnicode_AsUTF8(o) : NULL;
}

static PyObject *b_print(PyObject *args) {
    char buf[4096];
    size_t used = 0;
    buf[0] = 0;
    for (int i = 0; i < PyMini_ArgCount(args); i++) {
        PyObject *s = PyObject_Str(PyMini_GetArg(args, i));
        const char *t = s ? PyUnicode_AsUTF8(s) : "";
        int w = snprintf(buf + used, sizeof(buf) - used, "%s%s", i ? " " : "", t);
        if (s) Py_DecRef(s);
        if (w < 0) break;
        used += (size_t)w;
        if (used >= sizeof(buf) - 1) { used = sizeof(buf) - 1; break; }
    }
    if (g_host.print) g_host.print(g_host.ctx, buf);
    return Py_None;
}

static PyObject *b_send(PyObject *args) {
    const char *text = PyMini_ArgCount(args) == 1 ? str_arg(args, 0) : NULL;
    if (!text) { PyMini_SetError("send(text) takes one string"); return NULL; }
    if (g_host.send) g_host.send(g_host.ctx, NULL, text);
    return Py_None;
}

static PyObject *b_send_to(PyObject *args) {
    const char *target = PyMini_ArgCount(args) == 2 ? str_arg(args, 0) : NULL;
    const char *text = PyMini_ArgCount(args) == 2 ? str_arg(args, 1) : NULL;
    if (!target || !text || !target[0]) { PyMini_SetError("send_to(target, text) takes two strings"); return NULL; }
    if (g_host.send) g_host.send(g_host.ctx, target, text);
    return Py_None;
}

static PyObject *b_set_away(PyObject *args) {
    if (PyMini_ArgCount(args) != 1) { PyMini_SetError("set_away(1) or set_away(0)"); return NULL; }
    if (g_host.set_away) g_host.set_away(g_host.ctx, PyMini_IsTrue(PyMini_GetArg(args, 0)));
    return Py_None;
}

static PyObject *b_is_away(PyObject *args) {
    (void)args;
    return PyBool_FromLong(g_host.is_away ? g_host.is_away(g_host.ctx) : 0);
}

static PyObject *b_my_nick(PyObject *args) {
    (void)args;
    const char *n = g_host.my_nick ? g_host.my_nick(g_host.ctx) : "";
    return PyUnicode_FromString(n ? n : "");
}

static PyObject *b_current_channel(PyObject *args) {
    (void)args;
    const char *c = g_host.current_channel ? g_host.current_channel(g_host.ctx) : "";
    return PyUnicode_FromString(c ? c : "");
}

static void keep_error(void) {
    snprintf(g_err, sizeof(g_err), "%s", PyMini_LastError());
}

void minibot_stop(void) {
    if (g_running) Py_Finalize();
    g_running = 0;
}

int minibot_start(const MiniBotHost *host, const char *script) {
    minibot_stop();
    g_err[0] = 0;
    g_host = *host;
    Py_Initialize();
    PyMini_SetLimits(BOT_STEPS_LOAD, BOT_MAX_DEPTH);
    PyMini_AddFunction("print", b_print);
    PyMini_AddFunction("send", b_send);
    PyMini_AddFunction("send_to", b_send_to);
    PyMini_AddFunction("set_away", b_set_away);
    PyMini_AddFunction("is_away", b_is_away);
    PyMini_AddFunction("my_nick", b_my_nick);
    PyMini_AddFunction("current_channel", b_current_channel);
    g_running = 1;
    PyMini_ResetSteps();
    if (PyMini_RunString(script ? script : "") < 0) {
        keep_error();
        minibot_stop();
        return -1;
    }
    return 0;
}

int minibot_running(void) { return g_running; }

int minibot_has_handler(void) {
    if (!g_running) return 0;
    PyObject *f = PyMini_GetGlobal("on_message");
    if (!f) return 0;
    Py_DecRef(f);
    return 1;
}

int minibot_on_message(const char *channel, const char *nick, const char *text) {
    if (!g_running) return 0;
    PyObject *f = PyMini_GetGlobal("on_message");
    if (!f) return 0;
    PyObject *args = PyMini_NewArgs();
    const char *v[3] = { channel ? channel : "", nick ? nick : "", text ? text : "" };
    for (int i = 0; i < 3; i++) {
        PyObject *s = PyUnicode_FromString(v[i]);
        PyMini_AppendArg(args, s);
        Py_DecRef(s);
    }
    PyMini_SetLimits(BOT_STEPS_MESSAGE, BOT_MAX_DEPTH);
    PyMini_ResetSteps();
    PyObject *r = PyObject_CallObject(f, args);
    int rc = 0;
    if (!r) { keep_error(); rc = -1; } else Py_DecRef(r);
    Py_DecRef(args);
    Py_DecRef(f);
    return rc;
}

const char *minibot_error(void) { return g_err; }
