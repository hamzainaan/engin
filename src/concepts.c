#include <stdlib.h>

#include "bitboard.h"
#include "eval.h"

#define FIRST_FILE 0x0101010101010101ULL
#define LAST_FILE 0x8080808080808080ULL
#define FIRST_RANK 0xFFULL
#define DARK_SQUARES 0xAA55AA55AA55AA55ULL
#define CENTRAL_FILES 0x3C3C3C3C3C3C3C3CULL
#define QUEENSIDE_FILES 0x0F0F0F0F0F0F0F0FULL
#define LONG_DIAGONALS 0x0000001818000000ULL
#define NO_QUEEN_RELIEF 6
#define KNIGHT_CHECK_UNITS 4
#define BISHOP_CHECK_UNITS 3
#define ROOK_CHECK_UNITS 4
#define QUEEN_CHECK_UNITS 4
#define SCOPE_BASE(type) ((type) == KNIGHT ? KNIGHT_SCOPE : (type) == BISHOP ? BISHOP_SCOPE : (type) == ROOK ? ROOK_SCOPE : QUEEN_SCOPE)

static const int DANGER_UNITS[7] = {0, 0, 2, 2, 3, 5, 0};

static uint64_t advance(uint64_t squares, int color) {
    return color == WHITE ? squares << 8 : squares >> 8;
}

static uint64_t fill_forward(uint64_t squares, int color) {
    for (int step = 8; step < 64; step *= 2)
        squares |= color == WHITE ? squares << step : squares >> step;
    return squares;
}

static uint64_t sideways(uint64_t squares) {
    return (squares & ~FIRST_FILE) >> 1 | (squares & ~LAST_FILE) << 1;
}

static uint64_t pawn_cover(uint64_t pawns, int color) {
    return sideways(advance(pawns, color));
}

static uint64_t ranks_from(int color, int first, int last) {
    uint64_t ranks = 0;

    for (int rank = first; rank <= last; rank++)
        ranks |= FIRST_RANK << 8 * relative_rank(rank, color);
    return ranks;
}

static int king_index(const Position *position, int color) {
    return bit_index(position->king_square[color]);
}

static int distance(int from, int to) {
    return max(abs((from & 7) - (to & 7)), abs((from >> 3) - (to >> 3)));
}

static uint64_t king_ring(const Position *position, int color) {
    int king = king_index(position, color);
    return KING_ATTACKS[king] | 1ULL << king | advance(KING_ATTACKS[king], color);
}

static void inspect_scope(Evaluation *eval, int color, int *units) {
    const Position *position = eval->position;
    uint64_t occupied = occupied_squares(position);
    uint64_t unsafe = pawn_cover(pieces_of(position, PAWN, !color), !color);
    uint64_t available = ~(unsafe | pieces_of(position, PAWN, color) | pieces_of(position, KING, color));
    uint64_t ring = king_ring(position, !color);
    int *terms = eval->terms[color];

    for (int type = KNIGHT; type <= QUEEN; type++)
        for (uint64_t pieces = pieces_of(position, type, color); pieces; pieces &= pieces - 1) {
            uint64_t attacks = piece_attacks(type, first_index(pieces), occupied);
            terms[SCOPE_BASE(type) + count_squares(attacks & available)]++;
            if (attacks & ring)
                *units += DANGER_UNITS[type] + count_squares(attacks & KING_ATTACKS[king_index(position, !color)]) / 2;
        }
}

static uint64_t safe_check_squares(const Evaluation *eval, int color) {
    uint64_t defended = eval->attacked[!color];
    uint64_t light_defence = eval->attacked_by[!color][KING] | eval->attacked_by[!color][QUEEN];
    uint64_t overrun = eval->attacked_twice[color] & ~eval->attacked_twice[!color] & light_defence;

    return ~eval->position->colored[color] & (~defended | overrun);
}

static void inspect_attack(Evaluation *eval, int color, int units) {
    static const int TERMS[4] = {SAFE_KNIGHT_CHECK, SAFE_BISHOP_CHECK, SAFE_ROOK_CHECK, SAFE_QUEEN_CHECK};
    static const int CHECK_UNITS[4] = {KNIGHT_CHECK_UNITS, BISHOP_CHECK_UNITS, ROOK_CHECK_UNITS, QUEEN_CHECK_UNITS};
    const Position *position = eval->position;
    uint64_t occupied = occupied_squares(position);
    uint64_t safe = safe_check_squares(eval, color);
    int king = king_index(position, !color);
    int *terms = eval->terms[color];
    uint64_t weak = KING_ATTACKS[king] & eval->attacked[color] & ~eval->attacked_twice[!color]
                  & ~eval->attacked_by[!color][PAWN];

    for (int type = KNIGHT; type <= QUEEN; type++) {
        uint64_t checks = piece_attacks(type, king, occupied) & eval->attacked_by[color][type] & safe;
        if (checks) {
            terms[TERMS[type - KNIGHT]] = 1;
            units += CHECK_UNITS[type - KNIGHT];
        }
    }
    terms[WEAK_KING_RING] = count_squares(weak);
    units += count_squares(weak);
    if (!pieces_of(position, QUEEN, color)) {
        terms[ATTACK_WITHOUT_QUEEN] = units > 0;
        units -= NO_QUEEN_RELIEF;
    }
    terms[KING_DANGER + max(0, min(units, DANGER_STEPS - 1))]++;
}

static void inspect_shelter(Evaluation *eval, int color) {
    const Position *position = eval->position;
    int king = king_index(position, color);
    int middle = max(1, min(6, king & 7));
    int king_rank = relative_rank(king >> 3, color);
    uint64_t in_front = ranks_from(color, king_rank, 7);

    for (int file = middle - 1; file <= middle + 1; file++) {
        uint64_t line = (FIRST_FILE << file) & in_front;
        uint64_t own = pieces_of(position, PAWN, color) & line;
        uint64_t theirs = pieces_of(position, PAWN, !color) & line;
        int shelter = 0;
        int storm = 0;

        if (own)
            shelter = relative_rank((color == WHITE ? first_index(own) : 63 - __builtin_clzll(own)) >> 3, color);
        if (theirs)
            storm = relative_rank((color == WHITE ? first_index(theirs) : 63 - __builtin_clzll(theirs)) >> 3, color);
        eval->terms[color][SHELTER_PAWN + min(shelter, 6)]++;
        if (storm && shelter && storm == shelter + 1)
            eval->terms[color][BLOCKED_STORM] += storm <= 3;
        else
            eval->terms[color][STORM_PAWN + min(storm, 6)]++;
    }
}

static void inspect_threats(Evaluation *eval, int color) {
    const Position *position = eval->position;
    int *terms = eval->terms[color];
    uint64_t theirs = position->colored[!color];
    uint64_t minors = theirs & (position->typed[KNIGHT] | position->typed[BISHOP]);
    uint64_t minor_attacks = eval->attacked_by[color][KNIGHT] | eval->attacked_by[color][BISHOP];
    uint64_t rook_attacks_made = eval->attacked_by[color][ROOK];
    uint64_t pawn_guarded = eval->attacked_by[!color][PAWN];
    uint64_t overloaded = theirs & ~pawn_guarded & eval->attacked_twice[color] & ~eval->attacked_twice[!color];
    uint64_t empty = ~occupied_squares(position);
    uint64_t pawns = pieces_of(position, PAWN, color);
    uint64_t pushes = advance(pawns, color) & empty;
    pushes |= advance(pushes & ranks_from(color, 2, 2), color) & empty;
    pushes &= ~pawn_guarded & (eval->attacked[color] | ~eval->attacked[!color]);
    uint64_t targets = theirs & ~position->typed[PAWN] & ~pawn_cover(pawns, color);

    terms[ROOK_HIT_BY_MINOR] = count_squares(minor_attacks & theirs & position->typed[ROOK]);
    terms[QUEEN_HIT_BY_MINOR] = count_squares(minor_attacks & theirs & position->typed[QUEEN]);
    terms[QUEEN_HIT_BY_ROOK] = count_squares(rook_attacks_made & theirs & position->typed[QUEEN]);
    terms[MINOR_HIT_BY_ROOK] = count_squares(rook_attacks_made & minors & ~pawn_guarded);
    terms[MINOR_HIT_BY_MINOR] = count_squares(minor_attacks & minors);
    terms[WEAK_TARGET] = count_squares(overloaded);
    terms[PAWN_PUSH_THREAT] = count_squares(pawn_cover(pushes, color) & targets);
    terms[KING_THREAT] = count_squares(eval->attacked_by[color][KING] & theirs & ~eval->attacked[!color]);
}

static void inspect_passer(Evaluation *eval, int index, int color) {
    const Position *position = eval->position;
    int *terms = eval->terms[color];
    int rank = relative_rank(index >> 3, color);
    uint64_t pawn = 1ULL << index;
    uint64_t stop = advance(pawn, color);
    uint64_t path = fill_forward(stop, color);
    uint64_t behind = rook_attacks(index, occupied_squares(position)) & fill_forward(advance(pawn, !color), !color);
    uint64_t pawns = pieces_of(position, PAWN, color);
    int weight = max(0, rank - 2);
    int stop_index = first_index(stop);
    int promotion = relative_rank(7, color) * 8 + (index & 7);
    bool defender_has_pieces = position->colored[!color] & ~(position->typed[PAWN] | position->typed[KING]);

    terms[PASSER_OWN_KING] += weight * min(5, distance(king_index(position, color), stop_index));
    terms[PASSER_ENEMY_KING] += weight * min(5, distance(king_index(position, !color), stop_index));
    terms[PASSER_FREE_PATH + rank - 1] += !(path & (occupied_squares(position) | eval->attacked[!color]));
    terms[PASSER_SAFE_STEP + rank - 1] += !(stop & (occupied_squares(position) | (eval->attacked[!color] & ~eval->attacked[color])));
    terms[PROTECTED_PASSER] += (pawn_cover(pawns, color) & pawn) != 0;
    terms[CONNECTED_PASSER] += (sideways(pawn | stop | advance(pawn, !color)) & pawns) != 0;
    terms[ROOK_BEHIND_PASSER] += (behind & pieces_of(position, ROOK, color)) != 0;
    terms[ENEMY_ROOK_BEHIND_PASSER] += (behind & pieces_of(position, ROOK, !color)) != 0;
    terms[OUTSIDE_PASSER] += abs((index & 7) - (king_index(position, !color) & 7)) >= 3;
    if (!defender_has_pieces && !(path & position->colored[color])) {
        int steps = min(5, 7 - rank);
        int chase = distance(king_index(position, !color), promotion) - (position->side != color);
        terms[UNSTOPPABLE_PASSER] += chase > steps;
    }
}

static void inspect_pawn_structure(Evaluation *eval, int color) {
    const Position *position = eval->position;
    int *terms = eval->terms[color];
    uint64_t own = pieces_of(position, PAWN, color);
    uint64_t theirs = pieces_of(position, PAWN, !color);
    uint64_t their_cover = pawn_cover(theirs, !color);
    uint64_t support = fill_forward(sideways(own), color);
    uint64_t their_front = fill_forward(advance(theirs, !color), !color);
    uint64_t passers = own & ~(their_front | sideways(their_front));
    uint64_t neighbours = fill_forward(sideways(own), WHITE) | fill_forward(sideways(own), BLACK);
    uint64_t backward = own & neighbours & ~support & advance(their_cover | theirs, !color);

    terms[BACKWARD_PAWN] = count_squares(backward & their_front);
    terms[BACKWARD_OPEN_PAWN] = count_squares(backward & ~their_front);
    terms[UNOPPOSED_ISOLATED_PAWN] = count_squares(own & ~neighbours & ~their_front);
    for (uint64_t pawns = own; pawns; pawns &= pawns - 1) {
        uint64_t pawn = pawns & -pawns;
        int rank = relative_rank(first_index(pawns) >> 3, color);
        terms[PHALANX_PAWN + rank - 1] += (sideways(pawn) & own) != 0;
        terms[SUPPORTED_PAWN + rank - 1] += (pawn_cover(own, color) & pawn) != 0;
    }
    terms[PAWN_MAJORITY] = (count_squares(own & QUEENSIDE_FILES) > count_squares(theirs & QUEENSIDE_FILES))
                         + (count_squares(own & ~QUEENSIDE_FILES) > count_squares(theirs & ~QUEENSIDE_FILES));
    for (uint64_t pawns = passers; pawns; pawns &= pawns - 1)
        inspect_passer(eval, first_index(pawns), color);
}

static void inspect_rooks(Evaluation *eval, int color) {
    const Position *position = eval->position;
    int *terms = eval->terms[color];
    uint64_t rooks = pieces_of(position, ROOK, color);
    int king = king_index(position, color);
    int king_file = king & 7;

    for (uint64_t pieces = rooks; pieces; pieces &= pieces - 1) {
        int index = first_index(pieces);
        uint64_t file = FIRST_FILE << (index & 7);
        uint64_t reach = rook_attacks(index, occupied_squares(position));
        int scope = count_squares(reach & ~position->colored[color]);
        bool cornered = relative_rank(king >> 3, color) == 0 && relative_rank(index >> 3, color) == 0
                     && ((king_file >= 4 && (index & 7) > king_file) || (king_file <= 3 && (index & 7) < king_file));

        if (!(file & pieces_of(position, PAWN, color)))
            terms[file & position->typed[PAWN] ? ROOK_HALF_OPEN_FILE : ROOK_OPEN_FILE]++;
        terms[TRAPPED_ROOK] += cornered && scope <= 3;
        terms[DOUBLED_ROOKS] += (reach & file & pieces) != 0;
    }
}

static void inspect_minors(Evaluation *eval, int color) {
    const Position *position = eval->position;
    int *terms = eval->terms[color];
    uint64_t own = pieces_of(position, PAWN, color);
    uint64_t bishops = pieces_of(position, BISHOP, color);
    uint64_t minors = bishops | pieces_of(position, KNIGHT, color);
    uint64_t blocked = own & advance(occupied_squares(position), !color) & CENTRAL_FILES;
    uint64_t holes = pawn_cover(own, color) & ranks_from(color, 3, 5)
                   & ~fill_forward(pawn_cover(pieces_of(position, PAWN, !color), !color), !color);

    for (uint64_t pieces = bishops; pieces; pieces &= pieces - 1) {
        int index = first_index(pieces);
        uint64_t shade = DARK_SQUARES & 1ULL << index ? DARK_SQUARES : ~DARK_SQUARES;
        uint64_t seen = bishop_attacks(index, position->typed[PAWN]) & LONG_DIAGONALS;

        terms[BAD_BISHOP] += count_squares(own & shade);
        terms[BLOCKED_BAD_BISHOP] += count_squares(blocked & shade);
        terms[BISHOP_LONG_DIAGONAL] += count_squares(seen) > 1;
    }
    terms[BISHOP_OUTPOST] = count_squares(bishops & holes);
    terms[MINOR_BEHIND_PAWN] = count_squares(minors & advance(position->typed[PAWN], !color));
    for (uint64_t pieces = minors; pieces; pieces &= pieces - 1)
        terms[MINOR_KING_DISTANCE] += distance(first_index(pieces), king_index(position, color));
}

static void inspect_space(Evaluation *eval, int color) {
    const Position *position = eval->position;
    uint64_t own = pieces_of(position, PAWN, color);
    uint64_t camp = CENTRAL_FILES & ranks_from(color, 1, 3) & ~own
                  & ~pawn_cover(pieces_of(position, PAWN, !color), !color);
    uint64_t sheltered = fill_forward(advance(own, !color), !color);
    int pieces = count_squares(position->colored[color] & ~(position->typed[PAWN] | position->typed[KING]));

    eval->terms[color][SPACE] = (count_squares(camp) + count_squares(camp & sheltered)) * pieces / 8;
}

static void inspect_imbalance(Evaluation *eval, int color) {
    const Position *position = eval->position;
    int surplus = count_squares(pieces_of(position, PAWN, color)) - 5;

    eval->terms[color][KNIGHT_WITH_PAWNS] = count_squares(pieces_of(position, KNIGHT, color)) * surplus;
    eval->terms[color][ROOK_WITH_PAWNS] = count_squares(pieces_of(position, ROOK, color)) * surplus;
}

static int officer_value(const Position *position, int color) {
    int value = 0;

    for (int type = KNIGHT; type <= QUEEN; type++)
        value += count_squares(pieces_of(position, type, color)) * PIECE_VALUES[type];
    return value;
}

static void inspect_scaling(Evaluation *eval, int leader) {
    const Position *position = eval->position;
    uint64_t bishops = position->typed[BISHOP];
    int pawns = count_squares(pieces_of(position, PAWN, leader));
    int own = officer_value(position, leader);
    int theirs = officer_value(position, !leader);
    bool small_lead = own - theirs <= PIECE_VALUES[BISHOP];
    bool opposite = count_squares(pieces_of(position, BISHOP, WHITE)) == 1
                 && count_squares(pieces_of(position, BISHOP, BLACK)) == 1
                 && count_squares(bishops & DARK_SQUARES) == 1;

    if (opposite) {
        bool bare = own == PIECE_VALUES[BISHOP] && theirs == PIECE_VALUES[BISHOP];
        eval->scaling[leader] |= 1 << (bare ? OPPOSITE_BISHOP_ENDING : OPPOSITE_BISHOP_MIDDLEGAME);
    }
    if (!pawns && small_lead)
        eval->scaling[leader] |= 1 << PAWNLESS_LEAD;
    if (pawns == 1 && small_lead)
        eval->scaling[leader] |= 1 << SINGLE_PAWN_LEAD;
    if (own == PIECE_VALUES[ROOK] && theirs == PIECE_VALUES[ROOK])
        eval->scaling[leader] |= 1 << ROOK_ENDING;
}

void inspect_concepts(Evaluation *eval) {
    for (int color = WHITE; color <= BLACK; color++) {
        int units = 0;

        inspect_scope(eval, color, &units);
        inspect_attack(eval, color, units);
        inspect_shelter(eval, color);
        inspect_threats(eval, color);
        inspect_pawn_structure(eval, color);
        inspect_rooks(eval, color);
        inspect_minors(eval, color);
        inspect_space(eval, color);
        inspect_imbalance(eval, color);
        inspect_scaling(eval, color);
    }
}
