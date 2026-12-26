#include "bitboard.h"

#define ROOK_TABLE_SIZE 102400
#define BISHOP_TABLE_SIZE 5248
#define MAX_SUBSETS 4096
#define MIN_SPREAD 6
#define MAGIC_SCRAMBLE 2685821657736338717ULL

uint64_t KNIGHT_ATTACKS[64];
uint64_t KING_ATTACKS[64];
uint64_t PAWN_ATTACKS[2][64];
uint64_t BETWEEN[64][64];
Magic ROOK_MAGICS[64];
Magic BISHOP_MAGICS[64];

static uint64_t rook_table[ROOK_TABLE_SIZE];
static uint64_t bishop_table[BISHOP_TABLE_SIZE];
static const uint64_t MAGIC_SEEDS[8] = {728, 10316, 55013, 32803, 12281, 15100, 16645, 255};
static uint64_t magic_state;

static uint64_t magic_random(void) {
    magic_state ^= magic_state >> 12;
    magic_state ^= magic_state << 25;
    magic_state ^= magic_state >> 27;
    return magic_state * MAGIC_SCRAMBLE;
}

static uint64_t sparse_factor(uint64_t mask) {
    uint64_t factor;

    do
        factor = magic_random() & magic_random() & magic_random();
    while (count_squares((mask * factor) >> 56) < MIN_SPREAD);
    return factor;
}

static uint64_t step_attacks(int square, const int *steps, int count) {
    uint64_t attacks = 0;

    for (int i = 0; i < count; i++)
        if (on_board(square + steps[i]))
            attacks |= square_bit(square + steps[i]);
    return attacks;
}

static uint64_t slow_slides(int square, const int *steps, uint64_t occupied) {
    uint64_t attacks = 0;

    for (int i = 0; i < 4; i++)
        for (int target = square + steps[i]; on_board(target); target += steps[i]) {
            attacks |= square_bit(target);
            if (occupied & square_bit(target))
                break;
        }
    return attacks;
}

static uint64_t blocker_mask(int square, const int *steps) {
    uint64_t mask = 0;

    for (int i = 0; i < 4; i++)
        for (int target = square + steps[i]; on_board(target) && on_board(target + steps[i]); target += steps[i])
            mask |= square_bit(target);
    return mask;
}

static bool fill_attacks(Magic *magic, const uint64_t *subsets, const uint64_t *attacks, int count) {
    static int filled[MAX_SUBSETS];
    static int attempt;

    attempt++;
    for (int i = 0; i < count; i++) {
        int slot = (subsets[i] * magic->factor) >> magic->shift;
        if (filled[slot] == attempt && magic->attacks[slot] != attacks[i])
            return false;
        filled[slot] = attempt;
        magic->attacks[slot] = attacks[i];
    }
    return true;
}

static uint64_t *init_magic(Magic *magic, int square, const int *steps, uint64_t *table) {
    static uint64_t subsets[MAX_SUBSETS];
    static uint64_t attacks[MAX_SUBSETS];
    int count = 0;
    uint64_t subset = 0;

    magic->mask = blocker_mask(square, steps);
    magic->shift = 64 - count_squares(magic->mask);
    magic->attacks = table;
    do {
        subsets[count] = subset;
        attacks[count++] = slow_slides(square, steps, subset);
        subset = (subset - magic->mask) & magic->mask;
    } while (subset);

    magic_state = MAGIC_SEEDS[rank_of(square)];
    do
        magic->factor = sparse_factor(magic->mask);
    while (!fill_attacks(magic, subsets, attacks, count));
    return table + count;
}

static void init_between(int from, const int *steps) {
    for (int i = 0; i < 8; i++) {
        uint64_t passed = 0;
        for (int to = from + steps[i]; on_board(to); to += steps[i]) {
            BETWEEN[bit_index(from)][bit_index(to)] = passed;
            passed |= square_bit(to);
        }
    }
}

void init_bitboards(void) {
    uint64_t *rooks = rook_table;
    uint64_t *bishops = bishop_table;

    for (int index = 0; index < 64; index++) {
        int square = square_of(index);
        int white_pawn[2] = {15, 17};
        int black_pawn[2] = {-15, -17};

        KNIGHT_ATTACKS[index] = step_attacks(square, KNIGHT_STEPS, 8);
        KING_ATTACKS[index] = step_attacks(square, KING_STEPS, 8);
        PAWN_ATTACKS[WHITE][index] = step_attacks(square, white_pawn, 2);
        PAWN_ATTACKS[BLACK][index] = step_attacks(square, black_pawn, 2);
        rooks = init_magic(&ROOK_MAGICS[index], square, ROOK_STEPS, rooks);
        bishops = init_magic(&BISHOP_MAGICS[index], square, BISHOP_STEPS, bishops);
        init_between(square, KING_STEPS);
    }
}
