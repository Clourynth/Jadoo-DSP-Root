#pragma once
#include <stdio.h>
#define ALOGV(...) ((void)0)
#define ALOGD(...) ((void)0)
#define ALOGW(...) ((void)0)
#define ALOGE(...) (fprintf(stderr, __VA_ARGS__), fprintf(stderr, "\n"))
