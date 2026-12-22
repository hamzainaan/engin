#ifndef EVAL_H
#define EVAL_H

#include "defs.h"

enum {
    BISHOP_PAIR = CRITERIA_COUNT,
    CONNECTED_PAWN,
    DOUBLED_PAWN,
    ISOLATED_PAWN,
    PASSED_PAWN,
    KNIGHT_MOBILITY = PASSED_PAWN + 6,
    ROOK_MOBILITY,
    QUEEN_MOBILITY,
    ATTACKED_BY_PAWN,
    KING_SHIELD,
    KING_PRESSURE,
    JOINT_ATTACK,
    KING_OPEN_FILES,
    LOOSE_PIECE,
    LOOSE_PAWN,
    BLOCKED_PASSER,
    CHECK_GIVEN,
    TWO_CHECKS_GIVEN,
    CHECK_PRESSURE,
    TERM_COUNT
};

typedef struct {
    const Position *position;
    int material[2];
    int bishops[2];
    int pawns_on_file[2][8];
    int phase;
    int pressure[2];
    int attackers[2];
    int terms[2][TERM_COUNT];
} Evaluation;

typedef struct {
    float tempo;
    float pieces[KING][2];
    float hands[QUEEN][2];
    float terms[TERM_COUNT][2];
    float placement[KING][64][2];
} EvalWeights;

Evaluation inspect_position(const Position *position, int engine_side);

#endif
