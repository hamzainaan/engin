#ifndef EVAL_H
#define EVAL_H

#include "defs.h"

#define DANGER_STEPS 20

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
    KNIGHT_SCOPE,
    BISHOP_SCOPE = KNIGHT_SCOPE + 9,
    ROOK_SCOPE = BISHOP_SCOPE + 14,
    QUEEN_SCOPE = ROOK_SCOPE + 15,
    SHELTER_PAWN = QUEEN_SCOPE + 28,
    STORM_PAWN = SHELTER_PAWN + 7,
    BLOCKED_STORM = STORM_PAWN + 7,
    KING_DANGER,
    SAFE_KNIGHT_CHECK = KING_DANGER + DANGER_STEPS,
    SAFE_BISHOP_CHECK,
    SAFE_ROOK_CHECK,
    SAFE_QUEEN_CHECK,
    WEAK_KING_RING,
    ATTACK_WITHOUT_QUEEN,
    ROOK_HIT_BY_MINOR,
    QUEEN_HIT_BY_MINOR,
    QUEEN_HIT_BY_ROOK,
    MINOR_HIT_BY_ROOK,
    MINOR_HIT_BY_MINOR,
    WEAK_TARGET,
    PAWN_PUSH_THREAT,
    KING_THREAT,
    PASSER_OWN_KING,
    PASSER_ENEMY_KING,
    PASSER_FREE_PATH,
    PASSER_SAFE_STEP = PASSER_FREE_PATH + 6,
    PROTECTED_PASSER = PASSER_SAFE_STEP + 6,
    CONNECTED_PASSER,
    ROOK_BEHIND_PASSER,
    ENEMY_ROOK_BEHIND_PASSER,
    UNSTOPPABLE_PASSER,
    OUTSIDE_PASSER,
    BACKWARD_PAWN,
    BACKWARD_OPEN_PAWN,
    UNOPPOSED_ISOLATED_PAWN,
    PAWN_MAJORITY,
    PHALANX_PAWN,
    SUPPORTED_PAWN = PHALANX_PAWN + 6,
    ROOK_OPEN_FILE = SUPPORTED_PAWN + 6,
    ROOK_HALF_OPEN_FILE,
    DOUBLED_ROOKS,
    TRAPPED_ROOK,
    BAD_BISHOP,
    BLOCKED_BAD_BISHOP,
    BISHOP_LONG_DIAGONAL,
    BISHOP_OUTPOST,
    MINOR_BEHIND_PAWN,
    MINOR_KING_DISTANCE,
    SPACE,
    KNIGHT_WITH_PAWNS,
    ROOK_WITH_PAWNS,
    TERM_COUNT
};

enum {
    OPPOSITE_BISHOP_ENDING,
    OPPOSITE_BISHOP_MIDDLEGAME,
    PAWNLESS_LEAD,
    SINGLE_PAWN_LEAD,
    ROOK_ENDING,
    SCALING_COUNT
};

typedef struct {
    const Position *position;
    int material[2];
    int bishops[2];
    int pawns_on_file[2][8];
    int phase;
    int pressure[2];
    int attackers[2];
    uint64_t attacked[2];
    uint64_t attacked_twice[2];
    uint64_t attacked_by[2][KING + 1];
    int scaling[2];
    int terms[2][TERM_COUNT];
} Evaluation;

typedef struct {
    float tempo;
    float pieces[KING][2];
    float hands[QUEEN][2];
    float terms[TERM_COUNT][2];
    float placement[KING][64][2];
    float scaling[SCALING_COUNT];
} EvalWeights;

Evaluation inspect_position(const Position *position, int engine_side);
void inspect_concepts(Evaluation *eval);

#endif
