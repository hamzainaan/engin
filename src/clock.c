#define _DEFAULT_SOURCE
#include <math.h>
#include <unistd.h>

#include "defs.h"

#define MOVES_AHEAD 25
#define RELAXED_SECONDS 10
#define PAUSE_STEP 10

static double seconds_per_move(const Clock *clock) {
    return clock->remaining / MOVES_AHEAD + clock->increment;
}

double calmness(const Clock *clock) {
    if (clock->remaining <= 0)
        return 1;
    return fmin(1, seconds_per_move(clock) / RELAXED_SECONDS);
}

static double random_bell_curve(void) {
    double sum = 0;
    for (int i = 0; i < 12; i++)
        sum += random_number() % 10000 / 10000.0;
    return sum - 6;
}

double human_thinking_time(const Clock *clock, const Situation *situation) {
    double strength = (options.elo - 1750) / 750.0;
    double used = 1 - clock->remaining / clock->initial;
    double opening = fmax(0, 20 - game.length) / 20;
    double mood = 0.83 * random_bell_curve();

    double effort = -1.63
                  + 0.59 * log(seconds_per_move(clock))
                  + 1.83 * used
                  - 1.34 * opening
                  - 0.15 * strength
                  + 0.29 * situation->hesitation
                  - 0.24 * situation->recapture
                  + 0.05 * situation->check
                  + 0.37 * fmin(situation->threat, 500) / 500
                  + 1.10 * situation->phase / 24
                  + mood;

    double longest = clock->remaining / 6 + clock->increment / 2;
    return fmin(exp(effort) - 0.5, longest);
}

void pause_until(long end) {
    while (current_time() < end && !stop_requested())
        usleep(PAUSE_STEP * 1000);
}
