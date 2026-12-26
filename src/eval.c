#include <stdlib.h>

#include "bitboard.h"
#include "eval.h"
#include "eval_weights.h"
#include "crazyhouse_eval_weights.h"
#include "three_check_eval_weights.h"

#define FULL_PHASE 24
#define CLEAR_ADVANTAGE 150
#define FULL_KNOWLEDGE 100
#define FIRST_FILE 0x0101010101010101ULL
#define CENTER_SQUARES 0x0000001818000000ULL

static const EvalWeights *const WEIGHTS[VARIANT_COUNT] = {
    [STANDARD] = &STANDARD_EVAL,
    [CRAZYHOUSE] = &CRAZYHOUSE_EVAL,
    [THREE_CHECK] = &THREE_CHECK_EVAL,
    [PROGRESSIVE] = &STANDARD_EVAL,
};

static const int PHASE_VALUES[7] = {0, 0, 1, 1, 2, 4, 0};
static const int PRESSURE_VALUES[7] = {0, 0, 2, 2, 3, 5, 0};

static const int STYLE_VALUES[CRITERIA_COUNT] = {
    [UNDERMINING] = 15,
    [OPEN_LINES] = 3,
    [KNIGHT_OUTPOSTS] = 25,
    [SQUARE_VACANCY] = 3,
    [BISHOP_OVER_KNIGHT] = 15,
    [RECAPTURING] = 15,
    [OFFER_SIMPLIFICATION] = 3,
    [KINGSIDE_PAWNS] = 6,
    [QUEENSIDE_PAWNS] = 6,
    [SIMPLIFICATION] = 3,
    [KING_ACTIVITY] = 8,
    [CENTER_CONTROL] = 4,
    [CENTER_PAWNS] = 6,
    [SEVENTH_RANK] = 12,
    [AVOID_EXCHANGES] = 3,
};

static const Aspect ASPECT_OF[TERM_COUNT] = {
    [UNDERMINING] = PAWNS,
    [OPEN_LINES] = ACTIVITY,
    [KNIGHT_OUTPOSTS] = ACTIVITY,
    [SQUARE_VACANCY] = CENTER,
    [BISHOP_OVER_KNIGHT] = ACTIVITY,
    [RECAPTURING] = EXCHANGES,
    [OFFER_SIMPLIFICATION] = EXCHANGES,
    [KINGSIDE_PAWNS] = PAWNS,
    [QUEENSIDE_PAWNS] = PAWNS,
    [SIMPLIFICATION] = EXCHANGES,
    [KING_ACTIVITY] = KINGS,
    [CENTER_CONTROL] = CENTER,
    [CENTER_PAWNS] = PAWNS,
    [SEVENTH_RANK] = ACTIVITY,
    [AVOID_EXCHANGES] = EXCHANGES,
    [BISHOP_PAIR] = ACTIVITY,
    [CONNECTED_PAWN] = PAWNS,
    [DOUBLED_PAWN] = PAWNS,
    [ISOLATED_PAWN] = PAWNS,
    [PASSED_PAWN] = PAWNS, PAWNS, PAWNS, PAWNS, PAWNS, PAWNS,
    [KNIGHT_MOBILITY] = ACTIVITY,
    [ROOK_MOBILITY] = ACTIVITY,
    [QUEEN_MOBILITY] = ACTIVITY,
    [ATTACKED_BY_PAWN] = LOOSENESS,
    [KING_SHIELD] = KINGS,
    [KING_PRESSURE] = KINGS,
    [JOINT_ATTACK] = KINGS,
    [KING_OPEN_FILES] = KINGS,
    [LOOSE_PIECE] = LOOSENESS,
    [LOOSE_PAWN] = LOOSENESS,
    [BLOCKED_PASSER] = PAWNS,
    [CHECK_GIVEN] = CHECKS,
    [TWO_CHECKS_GIVEN] = CHECKS,
    [CHECK_PRESSURE] = CHECKS,
    [KNIGHT_SCOPE ... SHELTER_PAWN - 1] = ACTIVITY,
    [SHELTER_PAWN ... ATTACK_WITHOUT_QUEEN] = KINGS,
    [ROOK_HIT_BY_MINOR ... KING_THREAT] = LOOSENESS,
    [PASSER_OWN_KING ... ROOK_OPEN_FILE - 1] = PAWNS,
    [ROOK_OPEN_FILE ... MINOR_KING_DISTANCE] = ACTIVITY,
    [SPACE] = CENTER,
    [KNIGHT_WITH_PAWNS] = ACTIVITY,
    [ROOK_WITH_PAWNS] = ACTIVITY,
};

static bool is_pawn(const Position *position, int square, int color) {
    return on_board(square) && position->board[square] == make_piece(PAWN, color);
}

static int pawns_beside(const Position *position, int square, int color) {
    return is_pawn(position, square - 1, color) + is_pawn(position, square + 1, color);
}

static uint64_t squares_ahead(int square, int color) {
    int rank = rank_of(square);
    uint64_t file = FIRST_FILE << file_of(square);

    if (color == WHITE)
        return rank < 7 ? file & ~0ULL << 8 * (rank + 1) : 0;
    return rank > 0 ? file & ~0ULL >> 8 * (8 - rank) : 0;
}

static bool enemy_pawn_ahead(const Position *position, int square, int color) {
    return on_board(square) && squares_ahead(square, color) & pieces_of(position, PAWN, !color);
}

static bool enemy_pawns_can_attack(const Position *position, int square, int color) {
    return enemy_pawn_ahead(position, square - 1, color)
        || enemy_pawn_ahead(position, square + 1, color);
}

static bool is_chain_support(const Position *position, int square, int color) {
    return is_pawn(position, square, color) && pawns_beside(position, square + forward(color), color) > 0;
}

static int undermined_pawns(const Position *position, int square, int color) {
    int ahead = square + forward(color);
    return is_chain_support(position, ahead - 1, !color) + is_chain_support(position, ahead + 1, !color);
}

static void count_material(Evaluation *eval) {
    for (uint64_t pieces = occupied_squares(eval->position); pieces; pieces &= pieces - 1) {
        int square = square_of(first_index(pieces));
        int piece = eval->position->board[square];
        int type = type_of(piece);
        int color = color_of(piece);

        eval->material[color] += PIECE_VALUES[type];
        eval->phase += PHASE_VALUES[type];
        if (type == BISHOP)
            eval->bishops[color]++;
        if (type == PAWN)
            eval->pawns_on_file[color][file_of(square)]++;
    }
    eval->phase = min(eval->phase, FULL_PHASE);
}

static void count_hands(Evaluation *eval) {
    for (int color = WHITE; color <= BLACK; color++)
        for (int type = PAWN; type <= QUEEN; type++)
            eval->material[color] += eval->position->hand[color][type] * PIECE_VALUES[type];
}

static bool is_isolated(const Evaluation *eval, int file, int color) {
    const int *pawns = eval->pawns_on_file[color];
    bool left_neighbour = file > 0 && pawns[file - 1];
    bool right_neighbour = file < 7 && pawns[file + 1];
    return !left_neighbour && !right_neighbour;
}

static void cover_squares(Evaluation *eval, uint64_t attacks, int type, int color) {
    eval->attacked_twice[color] |= eval->attacked[color] & attacks;
    eval->attacked[color] |= attacks;
    eval->attacked_by[color][type] |= attacks;
    eval->terms[color][CENTER_CONTROL] += count_squares(attacks & CENTER_SQUARES);
}

static int attack_squares(Evaluation *eval, int square, int type, int color) {
    int king = bit_index(eval->position->king_square[!color]);
    uint64_t zone = KING_ATTACKS[king] | 1ULL << king;
    uint64_t occupied = occupied_squares(eval->position);
    uint64_t attacks = piece_attacks(type, bit_index(square), occupied);

    cover_squares(eval, attacks, type, color);
    eval->pressure[color] += count_squares(attacks & zone) * PRESSURE_VALUES[type];
    return count_squares(attacks & ~occupied);
}

static void inspect_pawn(Evaluation *eval, int square, int color) {
    const Position *position = eval->position;
    int *terms = eval->terms[color];
    int file = file_of(square);
    int rank = relative_rank(rank_of(square), color);
    int wing = file <= 2 ? QUEENSIDE_PAWNS : file >= 5 ? KINGSIDE_PAWNS : CENTER_PAWNS;

    terms[wing] += rank - 1;
    terms[UNDERMINING] += undermined_pawns(position, square, color);
    terms[CONNECTED_PAWN] += pawns_beside(position, square - forward(color), color) > 0;
    terms[DOUBLED_PAWN] += eval->pawns_on_file[color][file] > 1;
    terms[ISOLATED_PAWN] += is_isolated(eval, file, color);
    if (!enemy_pawn_ahead(position, square, color) && !enemy_pawns_can_attack(position, square, color)) {
        terms[PASSED_PAWN + rank - 1]++;
        terms[BLOCKED_PASSER] += position->board[square + forward(color)] ? rank : 0;
    }
}

static void inspect_knight(Evaluation *eval, int square, int color) {
    const Position *position = eval->position;
    int *terms = eval->terms[color];
    int rank = relative_rank(rank_of(square), color);
    bool advanced = rank >= 3 && rank <= 5;
    bool supported = pawns_beside(position, square - forward(color), color) > 0;

    terms[KNIGHT_MOBILITY] += attack_squares(eval, square, KNIGHT, color);
    terms[BISHOP_OVER_KNIGHT]--;
    if (advanced && supported && !enemy_pawns_can_attack(position, square, color))
        terms[KNIGHT_OUTPOSTS]++;
}

static void inspect_bishop(Evaluation *eval, int square, int color) {
    int *terms = eval->terms[color];

    terms[OPEN_LINES] += attack_squares(eval, square, BISHOP, color);
    terms[BISHOP_OVER_KNIGHT]++;
}

static void inspect_rook(Evaluation *eval, int square, int color) {
    int *terms = eval->terms[color];
    int file = file_of(square);

    terms[ROOK_MOBILITY] += attack_squares(eval, square, ROOK, color);
    if (!eval->pawns_on_file[color][file])
        terms[OPEN_LINES] += eval->pawns_on_file[!color][file] ? 4 : 8;
    if (relative_rank(rank_of(square), color) == 6)
        terms[SEVENTH_RANK] += 2;
}

static void inspect_queen(Evaluation *eval, int square, int color) {
    int *terms = eval->terms[color];

    terms[QUEEN_MOBILITY] += attack_squares(eval, square, QUEEN, color);
    if (relative_rank(rank_of(square), color) == 6)
        terms[SEVENTH_RANK]++;
}

static void inspect_king(Evaluation *eval, int square, int color) {
    int shield = square + forward(color);

    eval->terms[color][KING_SHIELD] = pawns_beside(eval->position, shield, color) + is_pawn(eval->position, shield, color);
    if (eval->phase <= FULL_PHASE / 2)
        eval->terms[color][KING_ACTIVITY] = 6 - center_distance(square);
    for (int file = max(0, file_of(square) - 1); file <= min(7, file_of(square) + 1); file++)
        eval->terms[color][KING_OPEN_FILES] += !eval->pawns_on_file[color][file];
}

static void inspect_safety(Evaluation *eval, int color) {
    const Position *position = eval->position;
    uint64_t loose = position->colored[color] & ~position->typed[KING] & eval->attacked[!color] & ~eval->attacked[color];

    eval->terms[color][LOOSE_PAWN] = count_squares(loose & position->typed[PAWN]);
    eval->terms[color][LOOSE_PIECE] = count_squares(loose & ~position->typed[PAWN]);
}

static void inspect_pieces(Evaluation *eval) {
    for (uint64_t pieces = occupied_squares(eval->position); pieces; pieces &= pieces - 1) {
        int square = square_of(first_index(pieces));
        int piece = eval->position->board[square];
        int color = color_of(piece);
        int type = type_of(piece);
        int pressure = eval->pressure[color];

        if (type != PAWN && type != KING)
            eval->terms[color][ATTACKED_BY_PAWN] += pawns_beside(eval->position, square + forward(color), !color) > 0;

        switch (type) {
            case PAWN:
                inspect_pawn(eval, square, color);
                cover_squares(eval, PAWN_ATTACKS[color][first_index(pieces)], PAWN, color);
                break;
            case KNIGHT: inspect_knight(eval, square, color); break;
            case BISHOP: inspect_bishop(eval, square, color); break;
            case ROOK: inspect_rook(eval, square, color); break;
            case QUEEN: inspect_queen(eval, square, color); break;
            case KING: inspect_king(eval, square, color); break;
        }
        eval->attackers[color] += eval->pressure[color] > pressure;
    }
    for (int color = WHITE; color <= BLACK; color++)
        cover_squares(eval, KING_ATTACKS[bit_index(eval->position->king_square[color])], KING, color);
    for (int color = WHITE; color <= BLACK; color++)
        inspect_safety(eval, color);
}

static void inspect_vacancy(Evaluation *eval, int color) {
    const Position *position = eval->position;

    for (int rank = 2; rank <= 4; rank++) {
        for (int file = 2; file <= 5; file++) {
            int square = make_square(file, relative_rank(rank, color));
            bool attacked = pawns_beside(position, square + forward(color), !color) > 0;
            eval->terms[color][SQUARE_VACANCY] += !position->board[square] && !attacked;
        }
    }
}

static void inspect_exchanges(Evaluation *eval, int side) {
    int *terms = eval->terms[side];
    int advantage = eval->material[side] - eval->material[!side];
    int exchanged = FULL_PHASE - eval->phase;

    terms[SIMPLIFICATION] = exchanged;
    if (advantage >= CLEAR_ADVANTAGE)
        terms[OFFER_SIMPLIFICATION] = exchanged;
    else if (advantage <= -CLEAR_ADVANTAGE)
        terms[OFFER_SIMPLIFICATION] = -exchanged;
    else
        terms[AVOID_EXCHANGES] = -exchanged;
}

static void inspect_checks(Evaluation *eval, int color) {
    int given = CHECKS_TO_WIN - eval->position->checks_left[color];

    eval->terms[color][CHECK_GIVEN] = given > 0;
    eval->terms[color][TWO_CHECKS_GIVEN] = given > 1;
    eval->terms[color][CHECK_PRESSURE] = given * eval->pressure[color];
}

Evaluation inspect_position(const Position *position, int engine_side) {
    Evaluation eval = {.position = position};

    count_material(&eval);
    count_hands(&eval);
    inspect_pieces(&eval);
    for (int color = WHITE; color <= BLACK; color++) {
        eval.terms[color][BISHOP_PAIR] = eval.bishops[color] > 1;
        eval.terms[color][KING_PRESSURE] = eval.pressure[color];
        eval.terms[color][JOINT_ATTACK] = min(eval.pressure[color] * eval.attackers[color] / 4, 60);
        inspect_vacancy(&eval, color);
        if (position->variant == THREE_CHECK)
            inspect_checks(&eval, color);
    }
    if (position->variant != CRAZYHOUSE)
        inspect_exchanges(&eval, engine_side);
    inspect_concepts(&eval);
    return eval;
}

void measure_criteria(const Position *position, int side, int *criteria) {
    Evaluation eval = inspect_position(position, side);
    for (int i = 0; i < CRITERIA_COUNT; i++)
        criteria[i] = STYLE_VALUES[i] * (eval.terms[side][i] - eval.terms[!side][i]);
}

static double blend(const float *weights, double opening) {
    return weights[0] * opening + weights[1] * (1 - opening);
}

static bool only_mate_matters(const Evaluation *eval) {
    const Position *position = eval->position;
    int weaker = eval->material[WHITE] ? BLACK : WHITE;

    return position->variant != CRAZYHOUSE && !position->typed[PAWN]
        && !eval->material[weaker] && eval->material[!weaker] >= PIECE_VALUES[ROOK];
}

static int chase_lone_king(const Evaluation *eval, int hunter) {
    int king = eval->position->king_square[hunter];
    int prey = eval->position->king_square[!hunter];
    int files = abs(file_of(king) - file_of(prey));
    int ranks = abs(rank_of(king) - rank_of(prey));

    if (eval->position->variant == CRAZYHOUSE || eval->material[!hunter] || eval->material[hunter] < PIECE_VALUES[ROOK])
        return 0;
    return 30 * center_distance(prey) - 15 * (files + ranks);
}

static double placement_of(const Position *position, int square, const EvalWeights *weights, double opening) {
    int piece = position->board[square];
    int own_square = color_of(piece) == WHITE ? square : square ^ 0x70;
    int index = rank_of(own_square) * 8 + file_of(own_square);
    return blend(weights->placement[type_of(piece) - 1][index], opening);
}

static double style_of(const Evaluation *eval, int side, int criterion) {
    int balance = eval->terms[side][criterion] - eval->terms[!side][criterion];
    return balance * STYLE_VALUES[criterion] * options.persona->tastes[criterion] / 200.0;
}

static int knowledge(void) {
    return options.limit_strength ? options.level.knowledge : FULL_KNOWLEDGE;
}

static double drawishness(const Evaluation *eval, const EvalWeights *weights, int leader) {
    double remaining = 1;

    for (int i = 0; i < SCALING_COUNT; i++)
        if (eval->scaling[leader] & 1 << i)
            remaining *= 1 - weights->scaling[i] * knowledge() / FULL_KNOWLEDGE;
    return remaining;
}

int evaluate(const Position *position, int engine_side) {
    Evaluation eval = inspect_position(position, engine_side);
    const EvalWeights *weights = WEIGHTS[position->variant];
    double opening = (double)eval.phase / FULL_PHASE;
    int side = position->side;
    double material = chase_lone_king(&eval, side) - chase_lone_king(&eval, !side);
    double positional = 0;
    double style = 0;
    int insight = only_mate_matters(&eval) ? 0 : knowledge();

    for (uint64_t pieces = occupied_squares(position); pieces; pieces &= pieces - 1) {
        int square = square_of(first_index(pieces));
        int piece = position->board[square];
        int sign = color_of(piece) == side ? 1 : -1;
        material += sign * blend(weights->pieces[type_of(piece) - 1], opening);
        positional += sign * placement_of(position, square, weights, opening);
    }
    for (int type = PAWN; type <= QUEEN; type++)
        material += (position->hand[side][type] - position->hand[!side][type]) * blend(weights->hands[type - 1], opening);

    for (int i = 0; i < TERM_COUNT; i++) {
        int balance = eval.terms[side][i] - eval.terms[!side][i];
        if (balance)
            positional += balance * blend(weights->terms[i], opening);
    }
    for (int i = 0; i < CRITERIA_COUNT; i++)
        if (options.persona->tastes[i])
            style += style_of(&eval, side, i);

    double score = material + (positional + style + weights->tempo) * insight / FULL_KNOWLEDGE;
    return (int)(score * drawishness(&eval, weights, score > 0 ? side : !side));
}

void measure_aspects(const Position *position, int side, int *aspects) {
    Evaluation eval = inspect_position(position, side);
    const EvalWeights *weights = WEIGHTS[position->variant];
    double opening = (double)eval.phase / FULL_PHASE;
    double scale = (double)knowledge() / FULL_KNOWLEDGE;
    double values[ASPECT_COUNT] = {[MATERIAL] = chase_lone_king(&eval, side) - chase_lone_king(&eval, !side)};

    for (int square = 0; square < 128; square++) {
        int piece = position->board[square];
        if (!on_board(square) || !piece)
            continue;

        int type = type_of(piece);
        int sign = color_of(piece) == side ? 1 : -1;
        Aspect aspect = type == PAWN ? PAWNS : type == KING ? KINGS : ACTIVITY;
        values[MATERIAL] += sign * blend(weights->pieces[type - 1], opening);
        values[aspect] += sign * placement_of(position, square, weights, opening) * scale;
    }
    for (int type = PAWN; type <= QUEEN; type++)
        values[HANDS] += (position->hand[side][type] - position->hand[!side][type]) * blend(weights->hands[type - 1], opening);

    for (int i = 0; i < TERM_COUNT; i++)
        values[ASPECT_OF[i]] += (eval.terms[side][i] - eval.terms[!side][i]) * blend(weights->terms[i], opening) * scale;
    for (int i = 0; i < CRITERIA_COUNT; i++)
        values[ASPECT_OF[i]] += style_of(&eval, side, i) * scale;
    double total = 0;
    for (int i = 0; i < ASPECT_COUNT; i++)
        total += values[i];
    total += weights->tempo * scale * (side == position->side ? 1 : -1);
    double remaining = drawishness(&eval, weights, total > 0 ? side : !side);
    for (int i = 0; i < ASPECT_COUNT; i++)
        aspects[i] = (int)(values[i] * remaining);
}
