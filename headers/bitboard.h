#ifndef BITBOARD_H
#define BITBOARD_H

#include "defs.h"

typedef struct {
    uint64_t mask;
    uint64_t factor;
    uint64_t *attacks;
    int shift;
} Magic;

extern uint64_t KNIGHT_ATTACKS[64];
extern uint64_t KING_ATTACKS[64];
extern uint64_t PAWN_ATTACKS[2][64];
extern uint64_t BETWEEN[64][64];
extern Magic ROOK_MAGICS[64];
extern Magic BISHOP_MAGICS[64];

void init_bitboards(void);

static inline int bit_index(int square) { return (square + (square & 7)) >> 1; }
static inline int square_of(int index) { return index + (index & ~7); }
static inline int first_index(uint64_t squares) { return __builtin_ctzll(squares); }
static inline int count_squares(uint64_t squares) { return __builtin_popcountll(squares); }
static inline uint64_t occupied_squares(const Position *position) { return position->colored[WHITE] | position->colored[BLACK]; }

static inline uint64_t pieces_of(const Position *position, int type, int color) {
    return position->typed[type] & position->colored[color];
}

static inline uint64_t magic_attacks(const Magic *magic, uint64_t occupied) {
    return magic->attacks[((occupied & magic->mask) * magic->factor) >> magic->shift];
}

static inline uint64_t rook_attacks(int index, uint64_t occupied) {
    return magic_attacks(&ROOK_MAGICS[index], occupied);
}

static inline uint64_t bishop_attacks(int index, uint64_t occupied) {
    return magic_attacks(&BISHOP_MAGICS[index], occupied);
}

static inline uint64_t piece_attacks(int type, int index, uint64_t occupied) {
    switch (type) {
        case KNIGHT: return KNIGHT_ATTACKS[index];
        case BISHOP: return bishop_attacks(index, occupied);
        case ROOK: return rook_attacks(index, occupied);
        case QUEEN: return rook_attacks(index, occupied) | bishop_attacks(index, occupied);
        case KING: return KING_ATTACKS[index];
        default: return 0;
    }
}

static inline uint64_t attackers_to(const Position *position, int square, int color, uint64_t occupied) {
    int index = bit_index(square);
    uint64_t queens = position->typed[QUEEN];
    uint64_t attackers = (PAWN_ATTACKS[!color][index] & position->typed[PAWN])
                       | (KNIGHT_ATTACKS[index] & position->typed[KNIGHT])
                       | (rook_attacks(index, occupied) & (position->typed[ROOK] | queens))
                       | (bishop_attacks(index, occupied) & (position->typed[BISHOP] | queens));

    attackers &= position->colored[color];
    attackers |= KING_ATTACKS[index] & square_bit(position->king_square[color]);
    return attackers & occupied;
}

#endif
