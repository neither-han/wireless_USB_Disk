#include "nh.h"
// No network credentials in NVS. Only accept the root file at a stable public epoch.
bool read_network(Network *out) {
    size_t n;
    char buf[1025];
    return available && view() && read_small(CONFIG_PATH, buf, sizeof(buf) - 1, &n) && unchanged() &&
           parse(buf, n, out);
}
