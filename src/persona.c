#include <math.h>
#include <strings.h>

#include "defs.h"

#define LEVEL_GAP 500
#define LEVEL_COUNT 4

static const Level LEVELS[LEVEL_COUNT] = {
    {.budget = 5, .calculation = 6.5, .intuition = 0.8, .capture_depth = 2, .knowledge = 30},
    {.budget = 8, .calculation = 16, .intuition = 0.8, .capture_depth = 5, .knowledge = 55},
    {.budget = 11.7, .calculation = 71, .intuition = 0.8, .capture_depth = 7, .knowledge = 77},
    {.budget = 15, .calculation = 200, .intuition = 0.8, .capture_depth = 10, .knowledge = 100},
};

const Persona PERSONAS[] = {
    {"Balanced", 0, {0}},
    {"Attacker", 25, {
        [KINGSIDE_PAWNS] = 220,
        [SIMPLIFICATION] = -670,
        [OPEN_LINES] = 50,
        [AVOID_EXCHANGES] = 35,
        [CENTER_CONTROL] = 40,
        [SEVENTH_RANK] = 30,
    }},
    {"Solid", 40, {
        [KINGSIDE_PAWNS] = -180,
        [CENTER_PAWNS] = -95,
        [QUEENSIDE_PAWNS] = -60,
        [RECAPTURING] = 125,
        [SIMPLIFICATION] = 400,
        [KING_ACTIVITY] = -50,
    }},
    {"Positional", -15, {
        [KNIGHT_OUTPOSTS] = 80,
        [SQUARE_VACANCY] = 165,
        [CENTER_CONTROL] = 75,
        [UNDERMINING] = 95,
        [KINGSIDE_PAWNS] = -70,
    }},
    {"Technician", 0, {
        [SIMPLIFICATION] = 670,
        [OFFER_SIMPLIFICATION] = 75,
        [KING_ACTIVITY] = 150,
        [SEVENTH_RANK] = 65,
    }},
    {"Fighter", 0, {
        [SIMPLIFICATION] = -800,
        [AVOID_EXCHANGES] = 70,
        [RECAPTURING] = -125,
        [OFFER_SIMPLIFICATION] = -50,
        [CENTER_PAWNS] = 60,
    }},
    {"Grinder", 0, {
        [OFFER_SIMPLIFICATION] = 50,
        [QUEENSIDE_PAWNS] = 150,
        [KING_ACTIVITY] = 100,
        [KINGSIDE_PAWNS] = -110,
        [SIMPLIFICATION] = 270,
    }},
    {"Expansionist", 0, {
        [KINGSIDE_PAWNS] = 180,
        [QUEENSIDE_PAWNS] = 150,
        [CENTER_PAWNS] = 155,
        [RECAPTURING] = -95,
    }},
    {"Strategist", 0, {
        [QUEENSIDE_PAWNS] = 180,
        [UNDERMINING] = 190,
        [SQUARE_VACANCY] = 125,
        [KNIGHT_OUTPOSTS] = 40,
    }},
    {"Hypermodern", 10, {
        [CENTER_PAWNS] = -190,
        [CENTER_CONTROL] = 95,
        [OPEN_LINES] = 50,
        [BISHOP_OVER_KNIGHT] = 95,
        [SQUARE_VACANCY] = 165,
    }},
    {"Classical", -15, {
        [CENTER_PAWNS] = 190,
        [CENTER_CONTROL] = 110,
        [KNIGHT_OUTPOSTS] = 30,
        [RECAPTURING] = 60,
    }},
    {"Bishops", 0, {
        [BISHOP_OVER_KNIGHT] = 190,
        [OPEN_LINES] = 75,
        [UNDERMINING] = 60,
    }},
    {"Knights", 10, {
        [BISHOP_OVER_KNIGHT] = -190,
        [KNIGHT_OUTPOSTS] = 95,
        [SQUARE_VACANCY] = 125,
    }},
    {"Infiltrator", -10, {
        [SEVENTH_RANK] = 130,
        [OPEN_LINES] = 75,
        [KING_ACTIVITY] = 125,
    }},
};

const int PERSONA_COUNT = sizeof PERSONAS / sizeof PERSONAS[0];

Options options = {
    .multipv = 1,
    .elo = 1500,
    .limit_strength = true,
    .human_timing = true,
    .persona = &PERSONAS[0],
};

const Persona *find_persona(const char *name) {
    for (int i = 0; i < PERSONA_COUNT; i++)
        if (!strcasecmp(name, PERSONAS[i].name))
            return &PERSONAS[i];
    return options.persona;
}

static double between(double low, double high, double progress) {
    return low + (high - low) * progress;
}

void update_level(void) {
    int climb = options.elo + options.persona->compensation - MIN_ELO;
    int step = min(climb / LEVEL_GAP, LEVEL_COUNT - 2);
    double progress = (double)climb / LEVEL_GAP - step;
    const Level *low = &LEVELS[step];
    const Level *high = &LEVELS[step + 1];

    options.level = (Level){
        .budget = between(low->budget, high->budget, progress),
        .calculation = low->calculation * pow(high->calculation / low->calculation, progress),
        .intuition = between(low->intuition, high->intuition, progress),
        .capture_depth = between(low->capture_depth, high->capture_depth, progress),
        .knowledge = between(low->knowledge, high->knowledge, progress),
    };
}
