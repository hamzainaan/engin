#include "defs.h"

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

    for (int type = PAWN; type <= QUEEN; type++) {
        if (!hand[type])
            continue;
        for (int square = 0; square < 128; square++) {
            bool last_rank = rank_of(square) == 0 || rank_of(square) == 7;
            if (on_board(square) && !position->board[square] && !(type == PAWN && last_rank))
                add_move(list, square, square, type, DROP);
        }
    }
}

static void generate_moves(const Position *position, MoveList *list) {
    list->count = 0;

    for (int square = 0; square < 128; square++) {
        int piece = position->board[square];
        if (!on_board(square) || !piece || color_of(piece) != position->side)
            continue;

        switch (type_of(piece)) {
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

static bool is_aligned(int a, int b) {
    int files = file_of(a) - file_of(b);
    int ranks = rank_of(a) - rank_of(b);
    return !files || !ranks || files == ranks || files == -ranks;
}

static int step_towards(int from, int to) {
    int files = file_of(to) - file_of(from);
    int ranks = rank_of(to) - rank_of(from);
    return ((ranks > 0) - (ranks < 0)) * 16 + (files > 0) - (files < 0);
}

static bool is_pinned(const Position *position, int square, int king) {
    if (!is_aligned(square, king))
        return false;

    int step = step_towards(king, square);
    int slider = step == 1 || step == -1 || step == 16 || step == -16 ? ROOK : BISHOP;
    int target = king + step;

    while (target != square && !position->board[target])
        target += step;
    if (target != square)
        return false;
    for (target += step; on_board(target) && !position->board[target];)
        target += step;
    if (!on_board(target) || !is_enemy(position, target))
        return false;
    return type_of(position->board[target]) == slider || type_of(position->board[target]) == QUEEN;
}

static bool is_legal(const Position *position, Move move) {
    Position next = play_move(position, move);
    return !is_attacked(&next, next.king_square[position->side], !position->side);
}

void generate_safe_moves(const Position *position, MoveList *list) {
    int king = position->king_square[position->side];
    bool checked = in_check(position);
    int legal = 0;

    generate_moves(position, list);
    for (int i = 0; i < list->count; i++) {
        Move move = list->items[i].move;
        bool risky = checked || (move.kind != DROP && (move.from == king || move.kind == EN_PASSANT || is_pinned(position, move.from, king)));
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
