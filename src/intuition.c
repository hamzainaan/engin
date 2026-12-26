#include <stdlib.h>

#include "bitboard.h"
#include "intuition.h"
#include "weights.h"
#include "crazyhouse_weights.h"
#include "three_check_weights.h"

#define CHESS960_CASTLING_DOUBT 0.6

#define PIECE_KINDS (KING + QUEEN)
#define LINEAR_MAX_ELO 2500

typedef const float (*FeatureTable)[FEATURE_COUNT][2];
typedef const float (*SquareTable)[64];

typedef struct {
    int pieces;
    FeatureTable features;
    SquareTable squares[2][2];
} MoveWeights;

typedef struct {
    int elo;
    int variant;
    double features[PIECE_KINDS][FEATURE_COUNT];
    double squares[2][PIECE_KINDS][64];
} TunedWeights;

#define SQUARE_TABLES(table) {{table[0][0], table[0][1]}, {table[1][0], table[1][1]}}

static const MoveWeights WEIGHTS[VARIANT_COUNT] = {
    [CRAZYHOUSE] = {KING + QUEEN, CRAZYHOUSE_FEATURES, SQUARE_TABLES(CRAZYHOUSE_SQUARES)},
    [THREE_CHECK] = {KING, THREE_CHECK_FEATURES, SQUARE_TABLES(THREE_CHECK_SQUARES)},
};

static TunedWeights tuned = {.variant = -1};

static bool holds(const uint8_t *board, int square, int piece) {
    return on_board(square) && board[square] == piece;
}

static int material_at_risk(const Position *position, int square) {
    int color = color_of(position->board[square]);
    return exchange_gain(position, square, !color);
}

static int square_distance(int a, int b) {
    return max(abs(file_of(a) - file_of(b)), abs(rank_of(a) - rank_of(b)));
}

static int count_mobility(const Position *position, int square) {
    int type = type_of(position->board[square]);
    uint64_t occupied = occupied_squares(position);

    if (type == PAWN || type == KING)
        return 0;
    return count_squares(piece_attacks(type, bit_index(square), occupied) & ~occupied);
}

IntuitionContext create_intuition(const Position *position) {
    static const int PHASE_VALUES[7] = {0, 0, 1, 1, 2, 4, 0};
    IntuitionContext context = {.position = position, .checked = in_check(position), .threatened_square = NO_SQUARE};

    for (uint64_t pieces = occupied_squares(position); pieces; pieces &= pieces - 1) {
        int square = square_of(first_index(pieces));
        int piece = position->board[square];

        context.phase += PHASE_VALUES[type_of(piece)];
        if (color_of(piece) != position->side || type_of(piece) == KING)
            continue;

        context.mobility[square] = count_mobility(position, square);
        int risk = material_at_risk(position, square);
        if (risk > context.worst_threat) {
            context.worst_threat = risk;
            context.threatened_square = square;
        }
    }

    context.phase = min(context.phase, 24);
    return context;
}

static int threat_value(const Position *next, int target, int attacker) {
    int value = PIECE_VALUES[type_of(next->board[target])];

    if (is_attacked(next, target, next->side))
        value -= PIECE_VALUES[type_of(next->board[attacker])];
    return max(0, value);
}

static int best_threat(const Position *next, int square) {
    int type = type_of(next->board[square]);
    int index = bit_index(square);
    uint64_t attacks = type == PAWN ? PAWN_ATTACKS[!next->side][index]
                     : type == KING ? 0
                     : piece_attacks(type, index, occupied_squares(next));
    int best = 0;

    for (attacks &= next->colored[next->side] & ~next->typed[KING]; attacks; attacks &= attacks - 1)
        best = max(best, threat_value(next, square_of(first_index(attacks)), square));
    return best;
}

static bool is_checkmate(const Position *position) {
    MoveList replies;
    generate_legal_moves(position, &replies);
    return !replies.count;
}

static bool pawn_on(const Position *position, int square, int color) {
    return holds(position->board, square, make_piece(PAWN, color));
}

static bool is_passed(const Position *position, int square, int color) {
    for (int file = -1; file <= 1; file++)
        for (int ahead = square + file + forward(color); on_board(ahead); ahead += forward(color))
            if (pawn_on(position, ahead, !color))
                return false;
    return true;
}

static int file_openness(const Position *position, int square, int color) {
    int openness = 2;

    for (int rank = 1; rank <= 6; rank++) {
        int other = make_square(file_of(square), rank);
        if (pawn_on(position, other, color))
            return 0;
        if (pawn_on(position, other, !color))
            openness = 1;
    }
    return openness;
}

static bool offers_trade(const Position *next, int square) {
    int piece = next->board[square];
    int attacker = cheapest_attacker(next, square, next->side, occupied_squares(next));
    return attacker != NO_SQUARE && type_of(next->board[attacker]) == type_of(piece);
}

static void view_tactics(const IntuitionContext *context, const Position *next, Move move, int *features) {
    const Position *position = context->position;
    int captured = captured_type(position, move);
    int enemy_control = count_attackers(next, move.to, next->side);
    int risk = enemy_control ? material_at_risk(next, move.to) : 0;
    int balance = PIECE_VALUES[captured] - risk;

    if (captured)
        features[CAPTURE_PAWN + captured - PAWN] = 1;
    features[RECAPTURE] = captured && position->last_captured && move.to == position->last_move.to;
    features[MATERIAL_GAIN] = max(0, balance);
    features[MATERIAL_LOSS] = max(0, -balance);
    features[ENEMY_CONTROL] = enemy_control;
    features[TRADE_OFFER] = enemy_control && type_of(next->board[move.to]) != PAWN && offers_trade(next, move.to);
    features[THREAT] = balance >= 0 ? best_threat(next, move.to) : 0;

    if (context->threatened_square == move.from)
        features[ESCAPE] = max(0, context->worst_threat - risk);
    else if (context->threatened_square != NO_SQUARE)
        features[IGNORED_THREAT] = material_at_risk(next, context->threatened_square);

    if (in_check(next)) {
        features[SAFE_CHECK] = balance >= 0;
        features[UNSAFE_CHECK] = balance < 0;
        features[CHECKMATE] = is_checkmate(next);
    }
    features[PROMOTION] = promotion_of(move) == QUEEN;
    features[UNDERPROMOTION] = promotion_of(move) && promotion_of(move) != QUEEN;
}

static bool loses_castling(const Position *position, const Position *next) {
    int own_rights = castling_right(position->side, KINGSIDE) | castling_right(position->side, QUEENSIDE);
    return (position->castling_rights & own_rights) != (next->castling_rights & own_rights);
}

static void view_geometry(const IntuitionContext *context, const Position *next, Move move, int *features) {
    const Position *position = context->position;
    int side = position->side;
    int type = moving_type(position, move);
    int enemy_king = position->king_square[!side];
    int progress = (rank_of(move.to) - rank_of(move.from)) * (side == WHITE ? 1 : -1);
    int distance = square_distance(move.from, move.to);
    bool has_history = is_played(position->last_move);

    features[RETREAT] = progress < 0;
    features[LONG_MOVE] = type == KNIGHT || type == PAWN || type == KING ? 0 : distance;
    features[DEFENDED_TARGET] = is_attacked(next, move.to, side);
    if (has_history)
        features[NEAR_LAST_MOVE] = 7 - square_distance(move.to, position->last_move.to);
    if (type != PAWN && type != KING)
        features[TOWARDS_KING] = square_distance(move.from, enemy_king) - square_distance(move.to, enemy_king);

    Move previous = position->previous_move;
    if (is_played(previous) && previous.to == move.from) {
        features[SAME_PIECE_AGAIN] = 1;
        features[UNDO_MOVE] = previous.from == move.to;
    }

    if (type == PAWN) {
        int ahead = move.to + forward(side);
        features[PASSED_PAWN_PUSH] = is_passed(position, move.from, side) ? relative_rank(rank_of(move.to), side) : 0;
        features[PAWN_CONTACT] = pawn_on(next, ahead - 1, !side) + pawn_on(next, ahead + 1, !side);
    }
    if (type == ROOK)
        features[OPEN_FILE] = file_openness(next, move.to, side) - file_openness(position, move.from, side);

    features[MOBILITY] = count_mobility(next, move.to) - context->mobility[move.from];
    features[LOSES_CASTLING] = move.kind != CASTLING && loses_castling(position, next);
    features[CASTLE] = move.kind == CASTLING;
    if (type == KING && move.kind != CASTLING)
        features[KING_WALK] = context->phase;
}

static void view_drop_chess(const IntuitionContext *context, Move move, int *features) {
    const Position *position = context->position;
    int own_king = position->king_square[position->side];
    int enemy_king = position->king_square[!position->side];

    features[BLOCKS_CHECK] = context->checked && move.kind == DROP;
    features[NEAR_ENEMY_KING] = max(0, 4 - square_distance(move.to, enemy_king));
    if (move.from != own_king)
        features[NEAR_OWN_KING] = max(0, 4 - square_distance(move.to, own_king));
}

static void view_three_check(const Position *next, int *features) {
    int side = !next->side;
    bool check = features[SAFE_CHECK] || features[UNSAFE_CHECK];

    features[SECOND_CHECK] = check && next->checks_left[side] == 1;
    features[LAST_CHECK_THREAT] = next->checks_left[!side] == 1 && can_give_check(next);
}

static bool attacks_square(const uint8_t *board, int from, int target) {
    int type = type_of(board[from]);
    int file = file_of(target) - file_of(from);
    int rank = rank_of(target) - rank_of(from);

    if (type == PAWN)
        return abs(file) == 1 && rank == (color_of(board[from]) == WHITE ? 1 : -1);
    if (type == KNIGHT)
        return abs(file * rank) == 2;

    bool straight = !file || !rank;
    bool diagonal = abs(file) == abs(rank);
    if (type == KING || !((type != BISHOP && straight) || (type != ROOK && diagonal)))
        return false;

    int step = make_square((file > 0) - (file < 0), (rank > 0) - (rank < 0));
    for (int square = from + step; square != target; square += step)
        if (board[square])
            return false;
    return true;
}

static void view_habits(const IntuitionContext *context, const Position *next, Move move, int *features) {
    const Position *position = context->position;
    int side = position->side;
    int type = moving_type(position, move);
    int behind = move.to - forward(side);
    Move last = position->last_move;
    Move previous = position->previous_move;

    features[LOSES_MATERIAL] = features[MATERIAL_LOSS] > 0;
    features[WINS_MATERIAL] = features[MATERIAL_GAIN] > 0;
    features[LEAVES_THREAT] = features[IGNORED_THREAT] > 0;
    features[MAKES_THREAT] = features[THREAT] > 0;
    features[FLEES_ATTACK] = type != KING && is_attacked(position, move.from, !side);
    features[PAWN_SUPPORT] = pawn_on(next, behind - 1, side) || pawn_on(next, behind + 1, side);
    features[KING_EVASION] = context->checked && type == KING;
    if (is_played(previous))
        features[NEAR_OWN_PLAN] = 7 - square_distance(move.to, previous.to);
    if (!is_played(last))
        return;

    int target = next->board[last.to];
    features[ATTACKS_LAST_MOVED] = last.to != move.to && target && color_of(target) != side && type_of(target) != KING
                                && attacks_square(next->board, move.to, last.to);
    features[BESIDE_LAST_MOVE] = square_distance(move.to, last.to) <= 1;
    features[TAKES_LAST_MOVED] = move.to == last.to && !position->last_captured && captured_type(position, move);
}

MoveView view_move(const IntuitionContext *context, Move move) {
    const Position *position = context->position;
    int flip = position->side == WHITE ? 0 : 0x70;
    int from = move.kind == CASTLING ? make_square(FILE_E, rank_of(move.from)) : move.from;
    Position next = play_move(position, move);
    MoveView view = {
        .variant = position->variant,
        .piece = moving_type(position, move) + (move.kind == DROP ? KING : 0),
        .from = from ^ flip,
        .to = move.to ^ flip,
        .phase = context->phase,
    };

    next.side = !position->side;

    view_tactics(context, &next, move, view.features);
    view_geometry(context, &next, move, view.features);
    if (position->variant == CRAZYHOUSE)
        view_drop_chess(context, move, view.features);
    if (position->variant == THREE_CHECK)
        view_three_check(&next, view.features);
    if (!WEIGHTS[position->variant].pieces)
        view_habits(context, &next, move, view.features);
    return view;
}

static void tune_linear(const MoveWeights *weights, int elo) {
    double strength = (min(elo, LINEAR_MAX_ELO) - 1750) / 750.0;

    for (int piece = 0; piece < weights->pieces; piece++) {
        for (int i = 0; i < FEATURE_COUNT; i++)
            tuned.features[piece][i] = weights->features[piece][i][0] + strength * weights->features[piece][i][1];
        for (int stage = 0; stage < 2; stage++)
            for (int square = 0; square < 64; square++)
                tuned.squares[stage][piece][square] = weights->squares[stage][0][piece][square]
                                                    + strength * weights->squares[stage][1][piece][square];
    }
}

static double blend(double low, double high, double share) {
    return low + share * (high - low);
}

static void tune_anchored(int elo) {
    int low = 0;
    while (low < ANCHOR_COUNT - 2 && elo >= ANCHOR_ELOS[low + 1])
        low++;
    double share = (double)(elo - ANCHOR_ELOS[low]) / (ANCHOR_ELOS[low + 1] - ANCHOR_ELOS[low]);
    share = share < 0 ? 0 : share > 1 ? 1 : share;

    for (int piece = 0; piece < KING; piece++) {
        for (int i = 0; i < FEATURE_COUNT; i++)
            tuned.features[piece][i] = blend(FEATURE_ANCHORS[low][piece][i], FEATURE_ANCHORS[low + 1][piece][i], share);
        for (int stage = 0; stage < 2; stage++)
            for (int square = 0; square < 64; square++)
                tuned.squares[stage][piece][square] = blend(SQUARE_ANCHORS[low][stage][piece][square],
                                                            SQUARE_ANCHORS[low + 1][stage][piece][square], share);
    }
}

static void tune_intuition(int elo, int variant) {
    if (WEIGHTS[variant].pieces)
        tune_linear(&WEIGHTS[variant], elo);
    else
        tune_anchored(elo);
    tuned.elo = elo;
    tuned.variant = variant;
}

static double square_appeal(const MoveView *view, int stage) {
    const double *table = tuned.squares[stage][view->piece - 1];
    double appeal = table[rank_of(view->to) * 8 + file_of(view->to)];

    if (view->piece <= KING)
        appeal -= table[rank_of(view->from) * 8 + file_of(view->from)];
    return appeal;
}

double intuition_score(const MoveView *view, int elo) {
    if (elo != tuned.elo || view->variant != tuned.variant)
        tune_intuition(elo, view->variant);

    double opening = view->phase / 24.0;
    const double *weights = tuned.features[view->piece - 1];
    double score = 0;

    for (int i = 0; i < FEATURE_COUNT; i++)
        score += view->features[i] * weights[i];

    if (options.chess960 && view->features[CASTLE])
        score -= CHESS960_CASTLING_DOUBT;
    score += opening * square_appeal(view, 0);
    score += (1 - opening) * square_appeal(view, 1);
    return score;
}
