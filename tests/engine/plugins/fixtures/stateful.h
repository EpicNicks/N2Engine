/* The state of the stateful test plugin (stateful.c), shared with the tests that give it one instance per peer */
#ifndef N2_STATEFUL_PLUGIN_H
#define N2_STATEFUL_PLUGIN_H

#include <stdint.h>

/* One peer's copy of the plugin: its functions and callbacks get it as their `user` pointer */
typedef struct n2_stateful_instance
{
    /* The simulation state: saved, loaded and hashed */
    int64_t total;
    uint64_t steps;
    /* A test's switches, not state: the next callbacks of the kind fail while set */
    int32_t fail_save;
    int32_t fail_load;
    int32_t fail_hash;
} n2_stateful_instance;

/* The bytes of one save: total and steps, little-endian */
#define N2_STATEFUL_BYTES 16u

#endif /* N2_STATEFUL_PLUGIN_H */
