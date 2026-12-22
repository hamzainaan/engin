#include <stdio.h>
#include <unistd.h>

#include "defs.h"

int main(void) {
    uint64_t seed = 0;

    getentropy(&seed, sizeof seed);
    seed_random(seed);
    init_keys();
    setvbuf(stdout, NULL, _IONBF, 0);
    uci_loop();
    return 0;
}
