#include <stdlib.h>

#include "intuition.h"
#include "weights.h"
#include "crazyhouse_weights.h"
#include "three_check_weights.h"

#define KING_VALUE 10000
#define CHESS960_CASTLING_DOUBT 0.6

typedef const float (*FeatureTable)[FEATURE_COUNT][2];
typedef const float (*SquareTable)[64];

typedef struct {
    FeatureTable features;
    SquareTable squares[2][2];
} MoveWeights;

#define SQUARE_TABLES(table) {{table[0][0], table[0][1]}, {table[1][0], table[1][1]}}

static const MoveWeights WEIGHTS[VARIANT_COUNT] = {
    [STANDARD] = {FEATURE_WEIGHTS, SQUARE_TABLES(SQUARE_WEIGHTS)},
    [CRAZYHOUSE] = {CRAZYHOUSE_FEATURES, SQUARE_TABLES(CRAZYHOUSE_SQUARES)},
    [THREE_CHECK] = {THREE_CHECK_FEATURES, SQUARE_TABLES(THREE_CHECK_SQUARES)},
    [PROGRESSIVE] = {FEATURE_WEIGHTS, SQUARE_TABLES(SQUARE_WEIGHTS)},
};

static int exchange_value(int piece) {
    return type_of(piece) == KING ? KING_VALUE : PIECE_VALUES[type_of(piece)];
}

static bool holds(const uint8_t *board, int square, int piece) {
    return on_board(square) && board[square] == piece;
}

static int find_stepper(const uint8_t *board, int target, const int *steps, int piece) {
    for (int i = 0; i < 8; i++)
        if (holds(board, target + steps[i], piece))
            return target + steps[i];
    return NO_SQUARE;
}

static int first_piece(const uint8_t *board, int target, int step) {
    int square = target + step;
    while (on_board(square) && !board[square])
        square += step;
    return on_board(square) ? square : NO_SQUARE;
}

static int find_cheapest_slider(const uint8_t *board, int target, int color) {
    int cheapest = NO_SQUARE;

    for (int i = 0; i < 8; i++) {
        int square = first_piece(board, target, KING_STEPS[i]);
        if (square == NO_SQUARE || color_of(board[square]) != color)
            continue;

        int type = type_of(board[square]);
        bool attacks = type == QUEEN || type == (i < 4 ? ROOK : BISHOP);
        if (attacks && (cheapest == NO_SQUARE || type < type_of(board[cheapest])))
            cheapest = square;
    }
    return cheapest;
}

static int find_cheapest_attacker(const uint8_t *board, int target, int color) {
    int behind = target - forward(color);
    int square;

    if (holds(board, behind - 1, make_piece(PAWN, color)))
        return behind - 1;
    if (holds(board, behind + 1, make_piece(PAWN, color)))
        return behind + 1;
    if ((square = find_stepper(board, target, KNIGHT_STEPS, make_piece(KNIGHT, color))) != NO_SQUARE)
        return square;
    if ((square = find_cheapest_slider(board, target, color)) != NO_SQUARE)
        return square;
    return find_stepper(board, target, KING_STEPS, make_piece(KING, color));
}

int win_exchange(uint8_t *board, int target, int color) {
    int attacker = find_cheapest_attacker(board, target, color);
    if (attacker == NO_SQUARE)
        return 0;

    int captured = board[target];
    int moved = board[attacker];
    board[target] = moved;
    board[attacker] = EMPTY;
    int gain = exchange_value(captured) - win_exchange(board, target, !color);
    board[target] = captured;
    board[attacker] = moved;
    return max(0, gain);
}

static int material_at_risk(const Position *position, int square) {
    int color = color_of(position->board[square]);
    if (find_cheapest_attacker(position->board, square, !color) == NO_SQUARE)
        return 0;

    Position copy = *position;
    return win_exchange(copy.board, square, !color);
}

static int square_distance(int a, int b) {
    return max(abs(file_of(a) - file_of(b)), abs(rank_of(a) - rank_of(b)));
}

static int count_mobility(const Position *position, int square) {
    int type = type_of(position->board[square]);
    int first = type == BISHOP ? 4 : 0;
    int last = type == ROOK ? 4 : 8;
    int mobility = 0;

    if (type == PAWN || type == KING)
        return 0;
    if (type == KNIGHT) {
        for (int i = 0; i < 8; i++)
            mobility += on_board(square + KNIGHT_STEPS[i]) && !position->board[square + KNIGHT_STEPS[i]];
        return mobility;
    }
    for (int i = first; i < last; i++)
        for (int target = square + KING_STEPS[i]; on_board(target) && !position->board[target]; target += KING_STEPS[i])
            mobility++;
    return mobility;
}

IntuitionContext create_intuition(const Position *position) {
    static const int PHASE_VALUES[7] = {0, 0, 1, 1, 2, 4, 0};
    IntuitionContext context = {.position = position, .checked = in_check(position), .threatened_square = NO_SQUARE};

    for (int square = 0; square < 128; square++) {
        int piece = position->board[square];
        if (!on_board(square) || !piece)
            continue;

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
    int piece = next->board[target];
    if (!on_board(target) || !piece || color_of(piece) != next->side || type_of(piece) == KING)
        return 0;

    int value = PIECE_VALUES[type_of(piece)];
    if (is_attacked(next, target, next->side))
        value -= PIECE_VALUES[type_of(next->board[attacker])];
    return max(0, value);
}

static int best_slider_threat(const Position *next, int square, const int *steps) {
    int best = 0;

    for (int i = 0; i < 4; i++) {
        int target = square + steps[i];
        while (on_board(target) && !next->board[target])
            target += steps[i];
        if (on_board(target))
            best = max(best, threat_value(next, target, square));
    }
    return best;
}

static int best_threat(const Position *next, int square) {
    int type = type_of(next->board[square]);
    int best = 0;

    if (type == PAWN) {
        int ahead = square + forward(!next->side);
        for (int target = ahead - 1; target <= ahead + 1; target += 2)
            if (on_board(target))
                best = max(best, threat_value(next, target, square));
    } else if (type == KNIGHT) {
        for (int i = 0; i < 8; i++)
            if (on_board(square + KNIGHT_STEPS[i]))
                best = max(best, threat_value(next, square + KNIGHT_STEPS[i], square));
    }
    if (type == BISHOP || type == QUEEN)
        best = max(best, best_slider_threat(next, square, BISHOP_STEPS));
    if (type == ROOK || type == QUEEN)
        best = max(best, best_slider_threat(next, square, ROOK_STEPS));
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
    int attacker = find_cheapest_attacker(next->board, square, next->side);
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
    features[DEFENDED_TARGET] = count_attackers(next, move.to, side) > 0;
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
    return view;
}

static double square_appeal(const MoveView *view, int stage, double strength) {
    const float *base = WEIGHTS[view->variant].squares[stage][0][view->piece - 1];
    const float *growth = WEIGHTS[view->variant].squares[stage][1][view->piece - 1];
    int from = rank_of(view->from) * 8 + file_of(view->from);
    int to = rank_of(view->to) * 8 + file_of(view->to);

    double appeal = base[to] + strength * growth[to];

    if (view->piece <= KING)
        appeal -= base[from] + strength * growth[from];
    return appeal;
}

double intuition_score(const MoveView *view, int elo) {
    double strength = (elo - 1750) / 750.0;
    double opening = view->phase / 24.0;
    const float (*weights)[2] = WEIGHTS[view->variant].features[view->piece - 1];
    double score = 0;

    for (int i = 0; i < FEATURE_COUNT; i++)
        if (view->features[i])
            score += view->features[i] * (weights[i][0] + strength * weights[i][1]);

    if (options.chess960 && view->features[CASTLE])
        score -= CHESS960_CASTLING_DOUBT;
    score += opening * square_appeal(view, 0, strength);
    score += (1 - opening) * square_appeal(view, 1, strength);
    return score;
}
