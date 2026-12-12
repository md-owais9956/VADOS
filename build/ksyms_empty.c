#include <stdint.h>
struct ksym { uint64_t addr; const char *name; };
const struct ksym ksym_table[1] = {{0, ""}};
const uint64_t ksym_count = 0;
