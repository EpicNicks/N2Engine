/* harness.c's own part that Layout.g.h needs */
#include <stddef.h>

#include <n2plugin.h>

typedef struct n2_layout_entry
{
    const char *name;
    size_t offset;
    size_t size;
} n2_layout_entry;

#ifdef _MSC_VER
#define N2_ALIGNOF(type) __alignof(type)
#else
#define N2_ALIGNOF(type) _Alignof(type)
#endif

#include "Layout.g.h"
