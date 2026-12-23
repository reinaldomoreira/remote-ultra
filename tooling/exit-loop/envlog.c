// TEMPORARY: reports each change of the environment, whether it adds a variable and how many threads run
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int threads(void) { int n = 0; DIR *d = opendir("/proc/self/task"); while (d && readdir(d)) n++; if (d) closedir(d); return n - 2; }
static void say(const char *call, const char *name) { fprintf(stderr, "ENV %s %s %s threads=%d\n", call, name, getenv(name) ? "replaces" : "ADDS", threads()); }
int setenv(const char *n, const char *v, int o) { say("setenv", n); return ((int (*)(const char *, const char *, int)) dlsym(RTLD_NEXT, "setenv"))(n, v, o); }
int putenv(char *s) { char n[256] = {0}; strncpy(n, s, strcspn(s, "=") < 255 ? strcspn(s, "=") : 255); say("putenv", n); return ((int (*)(char *)) dlsym(RTLD_NEXT, "putenv"))(s); }
