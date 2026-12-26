#include "bitboard.h"

#define SERIES_MATE_DEPTH 2

static void add_move(MoveList *list, int from, int to, int promotion, int kind) {
    Move move = {from, to, promotion, kind};
    list->items[list->count].move = move;
    list->items[list->count].score = 0;
    list->count++;
}

static void add_pawn_move(MoveList *list, int from, int to, int kind) {
    if (rank_of(to) != 0 && rank_of(to) != 7) {
        add_move(list, from, to, EMPTY, kind);
        return;
    }
    for (int promotion = QUEEN; promotion >= KNIGHT; promotion--)
        add_move(list, from, to, promotion, kind);
}

static bool is_enemy(const Position *position, int square) {
    int piece = position->board[square];
    return piece && color_of(piece) != position->side;
}

static void generate_pawn_moves(const Position *position, int from, MoveList *list) {
    int up = forward(position->side);
    int one_step = from + up;
    int two_steps = one_step + up;

    if (!position->board[one_step]) {
        add_pawn_move(list, from, one_step, NORMAL_MOVE);
        if (relative_rank(rank_of(from), position->side) == 1 && !position->board[two_steps])
            add_move(list, from, two_steps, EMPTY, DOUBLE_PUSH);
    }

    for (int to = one_step - 1; to <= one_step + 1; to += 2) {
        if (!on_board(to))
            continue;
        if (is_enemy(position, to))
            add_pawn_move(list, from, to, NORMAL_MOVE);
        else if (position->en_passant & square_bit(to))
            add_move(list, from, to, EMPTY, EN_PASSANT);
    }
}

static void generate_steps(const Position *position, int from, const int *steps, MoveList *list) {
    for (int i = 0; i < 8; i++) {
        int to = from + steps[i];
        if (on_board(to) && (!position->board[to] || is_enemy(position, to)))
            add_move(list, from, to, EMPTY, NORMAL_MOVE);
    }
}

static void generate_slides(const Position *position, int from, const int *steps, MoveList *list) {
    for (int i = 0; i < 4; i++) {
        int to = from + steps[i];
        while (on_board(to) && !position->board[to]) {
            add_move(list, from, to, EMPTY, NORMAL_MOVE);
            to += steps[i];
        }
        if (on_board(to) && is_enemy(position, to))
            add_move(list, from, to, EMPTY, NORMAL_MOVE);
    }
}

static bool can_castle(const Position *position, int king, int rook, int king_to, int rook_to) {
    int first = min(min(king, rook), min(king_to, rook_to));
    int last = max(max(king, rook), max(king_to, rook_to));

    for (int square = first; square <= last; square++)
        if (position->board[square] && square != king && square != rook)
            return false;

    for (int square = min(king, king_to); square <= max(king, king_to); square++)
        if (is_attacked(position, square, !position->side))
            return false;

    return true;
}

static void generate_castling(const Position *position, MoveList *list) {
    int side = position->side;
    int king = position->king_square[side];

    for (int wing = KINGSIDE; wing <= QUEENSIDE; wing++) {
        int rook = position->castling_rooks[side][wing];
        int king_to = make_square(wing == KINGSIDE ? FILE_G : FILE_C, home_rank(side));
        int rook_to = make_square(wing == KINGSIDE ? FILE_F : FILE_D, home_rank(side));

        if (!(position->castling_rights & castling_right(side, wing)))
            continue;
        if (can_castle(position, king, rook, king_to, rook_to))
            add_move(list, king, king_to, EMPTY, CASTLING);
    }
}

static void generate_drops(const Position *position, MoveList *list) {
    const uint8_t *hand = position->hand[position->side];
    uint64_t empty = ~occupied_squares(position);

    for (int type = PAWN; type <= QUEEN; type++) {
        if (!hand[type])
            continue;
        for (uint64_t squares = empty; squares; squares &= squares - 1) {
            int square = square_of(first_index(squares));
            bool last_rank = rank_of(square) == 0 || rank_of(square) == 7;
            if (!(type == PAWN && last_rank))
                add_move(list, square, square, type, DROP);
        }
    }
}

static void generate_moves(const Position *position, MoveList *list) {
    list->count = 0;

    for (uint64_t pieces = position->colored[position->side]; pieces; pieces &= pieces - 1) {
        int square = square_of(first_index(pieces));

        switch (type_of(position->board[square])) {
            case PAWN:
                generate_pawn_moves(position, square, list);
                break;
            case KNIGHT:
                generate_steps(position, square, KNIGHT_STEPS, list);
                break;
            case BISHOP:
                generate_slides(position, square, BISHOP_STEPS, list);
                break;
            case ROOK:
                generate_slides(position, square, ROOK_STEPS, list);
                break;
            case QUEEN:
                generate_slides(position, square, ROOK_STEPS, list);
                generate_slides(position, square, BISHOP_STEPS, list);
                break;
            case KING:
                generate_steps(position, square, KING_STEPS, list);
                break;
        }
    }

    generate_castling(position, list);
    if (position->variant == CRAZYHOUSE)
        generate_drops(position, list);
}

static uint64_t pinned_pieces(const Position *position, int king) {
    int index = bit_index(king);
    int enemy = !position->side;
    uint64_t queens = position->typed[QUEEN];
    uint64_t snipers = (rook_attacks(index, 0) & (position->typed[ROOK] | queens))
                     | (bishop_attacks(index, 0) & (position->typed[BISHOP] | queens));
    uint64_t pinned = 0;

    for (snipers &= position->colored[enemy]; snipers; snipers &= snipers - 1) {
        uint64_t blockers = BETWEEN[index][first_index(snipers)] & occupied_squares(position);
        if (blockers && !(blockers & (blockers - 1)))
            pinned |= blockers & position->colored[position->side];
    }
    return pinned;
}

static bool is_legal(const Position *position, Move move) {
    int side = position->side;
    int king = move.kind != DROP && move.from == position->king_square[side] ? move.to : position->king_square[side];
    uint64_t removed = square_bit(move.to);
    uint64_t occupied = occupied_squares(position);

    if (move.kind == CASTLING) {
        int wing = castling_wing(move);
        int rook_to = wing == KINGSIDE ? move.to - 1 : move.to + 1;
        occupied &= ~(square_bit(move.from) | square_bit(position->castling_rooks[side][wing]));
        occupied |= square_bit(move.to) | square_bit(rook_to);
    } else {
        if (move.kind != DROP)
            occupied &= ~square_bit(move.from);
        occupied |= square_bit(move.to);
    }
    if (move.kind == EN_PASSANT) {
        uint64_t captured = square_bit(move.to - forward(side));
        removed |= captured;
        occupied &= ~captured;
    }
    return !(attackers_to(position, king, !side, occupied) & ~removed);
}

void generate_safe_moves(const Position *position, MoveList *list) {
    int king = position->king_square[position->side];
    bool checked = in_check(position);
    uint64_t pinned = pinned_pieces(position, king);
    int legal = 0;

    generate_moves(position, list);
    for (int i = 0; i < list->count; i++) {
        Move move = list->items[i].move;
        bool risky = checked || (move.kind != DROP && (move.from == king || move.kind == EN_PASSANT || pinned & square_bit(move.from)));
        if (!risky || is_legal(position, move))
            list->items[legal++] = list->items[i];
    }
    list->count = legal;
}

static void generate_series_moves(const Position *position, MoveList *list, int depth);

static bool is_early_check(const Position *position, Move move, int depth) {
    MoveList replies;
    Position next = play_move(position, move);

    if (next.side == position->side)
        return false;
    if (depth == SERIES_MATE_DEPTH)
        return true;
    generate_series_moves(&next, &replies, depth + 1);
    return replies.count > 0;
}

static void generate_series_moves(const Position *position, MoveList *list, int depth) {
    int legal = 0;

    generate_safe_moves(position, list);
    if (position->moves_left == 1)
        return;
    for (int i = 0; i < list->count; i++)
        if (!is_early_check(position, list->items[i].move, depth))
            list->items[legal++] = list->items[i];
    list->count = legal;
}

void generate_legal_moves(const Position *position, MoveList *list) {
    list->count = 0;
    if (position->variant == THREE_CHECK && !position->checks_left[!position->side])
        return;
    if (position->variant == PROGRESSIVE)
        generate_series_moves(position, list, 0);
    else
        generate_safe_moves(position, list);
}

bool can_give_check(const Position *position) {
    MoveList list;

    generate_legal_moves(position, &list);
    for (int i = 0; i < list.count; i++) {
        Position next = play_move(position, list.items[i].move);
        if (in_check(&next))
            return true;
    }
    return false;
}
