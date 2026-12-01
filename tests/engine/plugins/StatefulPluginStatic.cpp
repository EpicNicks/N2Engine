// fixtures/stateful.c linked into engine_tests, as a plugin is linked into a web or iOS player (issue #480): its entry is
// n2_plugin_init_n2stateful, on every leg
#define N2_PLUGIN_STATIC 1

#include "fixtures/stateful.c"
