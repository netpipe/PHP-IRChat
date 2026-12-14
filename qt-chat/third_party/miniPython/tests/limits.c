/* Guard rails + embedding API for miniPython (EVOTE chat bot). */
#define MINI_PY_IMPLEMENTATION
#include "../miniPython.h"
#include <stdio.h>
#include <string.h>
static int pass=0, fail=0;
#define OK(c,msg) do{ if(c){pass++;printf("ok   %s\n",msg);} else {fail++;printf("FAIL %s  (err='%s')\n",msg,PyMini_LastError());} }while(0)
static char out[256];
static PyObject *c_say(PyObject *a){ PyObject *x=PyMini_GetArg(a,0); snprintf(out,sizeof out,"%s", PyMini_IsString(x)?PyUnicode_AsUTF8(x):"?"); return Py_None; }
static PyObject *c_fail(PyObject *a){ (void)a; PyMini_SetError("boom from C"); return NULL; }
int main(void){
  Py_Initialize();
  /* limits are OFF by default: a long loop must just run */
  OK(PyMini_RunString("i = 0\nwhile i < 300000:\n    i = i + 1\n")==0, "no limit by default (300k loop runs)");
  PyMini_SetLimits(100000, 50);
  PyMini_ResetSteps(); OK(PyMini_RunString("while True:\n    pass\n")==-1 && strstr(PyMini_LastError(),"step limit"), "infinite while stopped by step limit");
  PyMini_ResetSteps(); OK(PyMini_RunString("def f(n):\n    return f(n + 1)\nf(0)\n")==-1 && strstr(PyMini_LastError(),"RecursionError"), "runaway recursion stopped (no C stack overflow)");
  PyMini_ResetSteps(); OK(PyMini_RunString("x = range(1000000000)\n")==-1 && strstr(PyMini_LastError(),"MemoryError"), "huge range() refused");
  PyMini_ResetSteps(); OK(PyMini_RunString("x = 'a' * 1000000000\n")==-1 && strstr(PyMini_LastError(),"MemoryError"), "huge string repetition refused");
  PyMini_ResetSteps(); OK(PyMini_RunString("def g(n):\n    if n == 0:\n        return 0\n    return 1 + g(n - 1)\nr = g(40)\n")==0, "recursion under the depth limit still works");
  PyMini_ResetSteps(); OK(PyMini_RunString("x = [i for i in range(1000)]\n")==0, "normal work under limits");
  /* embedding API */
  OK(PyMini_AddFunction("say", c_say)==0 && PyMini_AddFunction("explode", c_fail)==0, "AddFunction");
  PyMini_ResetSteps(); OK(PyMini_RunString("say('hi ' + str(1 + 2))\n")==0 && !strcmp(out,"hi 3"), "script calls a C function");
  PyMini_ResetSteps(); OK(PyMini_RunString("explode()\n")==-1 && !strcmp(PyMini_LastError(),"boom from C"), "C function error reaches the script error");
  PyMini_ResetSteps(); OK(PyMini_RunString("def on_message(channel, nick, text):\n    say(channel + '|' + nick + '|' + text.upper())\n")==0, "define handler");
  PyObject *fn = PyMini_GetGlobal("on_message"); OK(fn!=NULL, "GetGlobal finds the handler");
  OK(PyMini_GetGlobal("nope")==NULL, "GetGlobal of a missing name is NULL");
  PyObject *args = PyMini_NewArgs();
  PyObject *a1=PyUnicode_FromString("#lobby"), *a2=PyUnicode_FromString("bob"), *a3=PyUnicode_FromString("!help");
  PyMini_AppendArg(args,a1); PyMini_AppendArg(args,a2); PyMini_AppendArg(args,a3); Py_DecRef(a1); Py_DecRef(a2); Py_DecRef(a3);
  PyMini_ResetSteps(); PyObject *r = PyObject_CallObject(fn, args);
  OK(r!=NULL && !strcmp(out,"#lobby|bob|!HELP"), "C calls the script handler with 3 args");
  if (r) Py_DecRef(r);
  Py_DecRef(args); Py_DecRef(fn);
  OK(PyMini_RunString("x = (\n")==-1 && PyMini_LastError()[0], "syntax error reported, not printed");
  OK(PyMini_RunString("print('still alive')\n")==0, "interpreter usable after errors");
  /* restart cycle like enabling/disabling the bot */
  for (int k=0;k<50;k++){ Py_Finalize(); Py_Initialize(); PyMini_AddFunction("say", c_say); PyMini_ResetSteps(); PyMini_RunString("def on_message(c, n, t):\n    say(t)\n"); }
  { PyObject *h = PyMini_GetGlobal("on_message"); OK(h!=NULL, "50 finalize/initialize cycles"); if (h) Py_DecRef(h); }
  Py_Finalize();
  printf("\n%d passed, %d failed\n", pass, fail); return fail?1:0;
}
