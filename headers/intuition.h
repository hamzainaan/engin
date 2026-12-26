#ifndef INTUITION_H
#define INTUITION_H

#include "defs.h"

enum {
    CAPTURE_PAWN,
    CAPTURE_KNIGHT,
    CAPTURE_BISHOP,
    CAPTURE_ROOK,
    CAPTURE_QUEEN,
    RECAPTURE,
    MATERIAL_GAIN,
    MATERIAL_LOSS,
    ESCAPE,
    IGNORED_THREAT,
    THREAT,
    SAFE_CHECK,
    UNSAFE_CHECK,
    CHECKMATE,
    PROMOTION,
    UNDERPROMOTION,
    CASTLE,
    RETREAT,
    LONG_MOVE,
    NEAR_LAST_MOVE,
    TOWARDS_KING,
    SAME_PIECE_AGAIN,
    UNDO_MOVE,
    DEFENDED_TARGET,
    PASSED_PAWN_PUSH,
    PAWN_CONTACT,
    OPEN_FILE,
    KING_WALK,
    MOBILITY,
    TRADE_OFFER,
    LOSES_CASTLING,
    ENEMY_CONTROL,
    BLOCKS_CHECK,
    NEAR_ENEMY_KING,
    NEAR_OWN_KING,
    SECOND_CHECK,
    LAST_CHECK_THREAT,
    LOSES_MATERIAL,
    WINS_MATERIAL,
    LEAVES_THREAT,
    MAKES_THREAT,
    NEAR_OWN_PLAN,
    ATTACKS_LAST_MOVED,
    FLEES_ATTACK,
    PAWN_SUPPORT,
    KING_EVASION,
    BESIDE_LAST_MOVE,
    TAKES_LAST_MOVED,
    FEATURE_COUNT
};

typedef struct {
    const Position *position;
    bool checked;
    int phase;
    int worst_threat;
    int threatened_square;
    int mobility[128];
} IntuitionContext;

typedef struct {
    int features[FEATURE_COUNT];
    int variant;
    int piece;
    int from;
    int to;
    int phase;
} MoveView;

IntuitionContext create_intuition(const Position *position);
MoveView view_move(const IntuitionContext *context, Move move);
double intuition_score(const MoveView *view, int elo);

#endif
