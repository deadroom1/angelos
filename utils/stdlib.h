#ifndef UTILS_STDLIB_H
#define UTILS_STDLIB_H

#include "../lib/types.h"

#ifdef __cplusplus
extern "C" {
#endif

char *itoa(int value, char *buffer, int base);
char *utoa(unsigned int value, char *buffer, int base);

#ifdef __cplusplus
}
#endif

#endif
