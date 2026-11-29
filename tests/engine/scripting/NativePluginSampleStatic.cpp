// samples/native-plugin linked into engine_tests, as the web and iOS will link a plugin (issue #480): its entry is
// n2_plugin_init_n2sample. It also shows that the C sample compiles as C++.
#define N2_PLUGIN_STATIC 1

#include "../../../samples/native-plugin/src/sample.c"
