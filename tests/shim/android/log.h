/* host shim for <android/log.h> */
#pragma once
#include <stdio.h>
#define ANDROID_LOG_INFO 4
static inline int __android_log_write(int prio, const char *tag, const char *text)
{
    (void)prio;
    extern int g_test_verbose;
    if (g_test_verbose)
        fprintf(stderr, "%s: %s\n", tag, text);
    return 0;
}
