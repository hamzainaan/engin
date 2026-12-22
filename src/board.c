#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "defs.h"

const int PIECE_VALUES[7] = {0, 100, 325, 325, 500, 950, 0};
const int KNIGHT_STEPS[8] = {33, 31, 18, 14, -33, -31, -18, -14};
const int ROOK_STEPS[4] = {1, -1, 16, -16};
const int BISHOP_STEPS[4] = {15, 17, -15, -17};
const int KING_STEPS[8] = {1, -1, 16, -16, 15, 17, -15, -17};

#define MAX_IN_HAND 32

static const char PIECE_LETTERS[] = ".PNBRQK..pnbrqk";

static uint64_t piece_keys[16][128];
static uint64_t castling_keys[16];
static uint64_t en_passant_keys[64];
static uint64_t side_key;
static uint64_t hand_keys[2][QUEEN + 1][MAX_IN_HAND];
static uint64_t check_keys[2][CHECKS_TO_WIN + 1];
static uint64_t series_keys[MAX_PLY];
static uint64_t random_state = 0x9e3779b97f4a7c15ULL;

uint64_t random_number(void) {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return random_state;
}

void seed_random(uint64_t seed) {
    random_state = (seed * 0x9e3779b97f4a7c15ULL) | 1;
}

void init_keys(void) {
    for (int piece = 0; piece < 16; piece++)
        for (int square = 0; square < 128; square++)
            piece_keys[piece][square] = random_number();

    for (int rights = 0; rights < 16; rights++)
        castling_keys[rights] = random_number();

    for (int square = 0; square < 64; square++)
        en_passant_keys[square] = random_number();

    side_key = random_number();

    for (int color = WHITE; color <= BLACK; color++)
        for (int type = PAWN; type <= QUEEN; type++)
            for (int count = 0; count < MAX_IN_HAND; count++)
                hand_keys[color][type][count] = random_number();

    for (int color = WHITE; color <= BLACK; color++)
        for (int count = 0; count <= CHECKS_TO_WIN; count++)
            check_keys[color][count] = random_number();

    for (int count = 0; count < MAX_PLY; count++)
        series_keys[count] = random_number();
}

static bool has_piece(const Position *position, int square, int piece) {
    return on_board(square) && position->board[square] == piece;
}

static int count_sliders(const Position *position, int square, const int *steps, int slider, int queen) {
    int count = 0;

    for (int i = 0; i < 4; i++) {
        int target = square + steps[i];
        while (on_board(target) && !position->board[target])
            target += steps[i];
        if (on_board(target))
            count += position->board[target] == slider || position->board[target] == queen;
    }
    return count;
}

static bool are_neighbours(int a, int b) {
    int files = file_of(a) - file_of(b);
    int ranks = rank_of(a) - rank_of(b);
    return a != b && files >= -1 && files <= 1 && ranks >= -1 && ranks <= 1;
}

int count_attackers(const Position *position, int square, int color) {
    int pawn = make_piece(PAWN, color);
    int knight = make_piece(KNIGHT, color);
    int queen = make_piece(QUEEN, color);
    int pawn_origin = square - forward(color);
    int count = 0;

    count += has_piece(position, pawn_origin - 1, pawn);
    count += has_piece(position, pawn_origin + 1, pawn);
    count += are_neighbours(position->king_square[color], square);
    for (int i = 0; i < 8; i++)
        count += has_piece(position, square + KNIGHT_STEPS[i], knight);

    count += count_sliders(position, square, ROOK_STEPS, make_piece(ROOK, color), queen);
    count += count_sliders(position, square, BISHOP_STEPS, make_piece(BISHOP, color), queen);
    return count;
}

static bool meets_slider(const Position *position, int square, const int *steps, int slider, int queen) {
    for (int i = 0; i < 4; i++) {
        int target = square + steps[i];
        while (on_board(target) && !position->board[target])
            target += steps[i];
        if (on_board(target) && (position->board[target] == slider || position->board[target] == queen))
            return true;
    }
    return false;
}

bool is_attacked(const Position *position, int square, int color) {
    int pawn_origin = square - forward(color);
    int queen = make_piece(QUEEN, color);

    if (has_piece(position, pawn_origin - 1, make_piece(PAWN, color)))
        return true;
    if (has_piece(position, pawn_origin + 1, make_piece(PAWN, color)))
        return true;
    if (are_neighbours(position->king_square[color], square))
        return true;
    for (int i = 0; i < 8; i++)
        if (has_piece(position, square + KNIGHT_STEPS[i], make_piece(KNIGHT, color)))
            return true;
    return meets_slider(position, square, ROOK_STEPS, make_piece(ROOK, color), queen)
        || meets_slider(position, square, BISHOP_STEPS, make_piece(BISHOP, color), queen);
}

bool in_check(const Position *position) {
    int side = position->side;
    return is_attacked(position, position->king_square[side], !side);
}

int captured_type(const Position *position, Move move) {
    if (move.kind == CASTLING)
        return EMPTY;
    if (move.kind == EN_PASSANT)
        return PAWN;
    return type_of(position->board[move.to]);
}

int moving_type(const Position *position, Move move) {
    return move.kind == DROP ? move.promotion : type_of(position->board[move.from]);
}

int center_distance(int square) {
    int file = file_of(square);
    int rank = rank_of(square);
    return max(3 - file, file - 4) + max(3 - rank, rank - 4);
}

static int lost_rights(const Position *position, int square) {
    int lost = 0;

    for (int color = WHITE; color <= BLACK; color++)
        for (int wing = KINGSIDE; wing <= QUEENSIDE; wing++)
            if (square == position->king_square[color] || square == position->castling_rooks[color][wing])
                lost |= castling_right(color, wing);
    return lost;
}

static void put_piece(Position *position, int square, int piece) {
    int removed = position->board[square];

    if (removed)
        position->key ^= piece_keys[removed][square];
    if (piece)
        position->key ^= piece_keys[piece][square];
    position->board[square] = piece;
}

static void change_hand(Position *position, int color, int type, int change) {
    uint8_t *count = &position->hand[color][type];

    position->key ^= hand_keys[color][type][*count % MAX_IN_HAND];
    *count += change;
    position->key ^= hand_keys[color][type][*count % MAX_IN_HAND];
}

static void update_hands(Position *next, const Position *position, Move move) {
    int side = position->side;
    int captured = captured_type(position, move);
    bool promoted = promotion_of(move) || position->promoted & square_bit(move.from);

    if (move.kind == DROP)
        change_hand(next, side, move.promotion, -1);
    if (captured)
        change_hand(next, side, position->promoted & square_bit(move.to) ? PAWN : captured, 1);

    next->promoted &= ~(square_bit(move.from) | square_bit(move.to));
    if (promoted)
        next->promoted |= square_bit(move.to);
}

static uint64_t state_key(const Position *position) {
    uint64_t key = castling_keys[position->castling_rights];

    if (position->side == BLACK)
        key ^= side_key;
    for (uint64_t squares = position->en_passant; squares; squares &= squares - 1)
        key ^= en_passant_keys[__builtin_ctzll(squares)];
    if (position->variant == THREE_CHECK)
        key ^= check_keys[WHITE][position->checks_left[WHITE]] ^ check_keys[BLACK][position->checks_left[BLACK]];
    if (position->variant == PROGRESSIVE)
        key ^= series_keys[position->moves_left % MAX_PLY];
    return key;
}

static void castle(Position *position, Move move) {
    int side = position->side;
    int wing = castling_wing(move);

    put_piece(position, move.from, EMPTY);
    put_piece(position, position->castling_rooks[side][wing], EMPTY);
    put_piece(position, move.to, make_piece(KING, side));
    put_piece(position, wing == KINGSIDE ? move.to - 1 : move.to + 1, make_piece(ROOK, side));
}

static uint64_t empty_squares(const Position *position, uint64_t squares) {
    uint64_t empty = 0;

    for (; squares; squares &= squares - 1) {
        int index = __builtin_ctzll(squares);
        if (!position->board[make_square(index % 8, index / 8)])
            empty |= squares & -squares;
    }
    return empty;
}

static void continue_series(Position *next, Move move) {
    int side = !next->side;
    bool double_step_undone = type_of(next->board[move.to]) == PAWN && move.kind != DOUBLE_PUSH;

    if (double_step_undone)
        next->passed_squares &= ~square_bit(move.from - forward(side));
    next->passed_squares |= next->en_passant;
    next->en_passant = 0;
    next->moves_left--;

    if (next->moves_left && !in_check(next)) {
        next->side = side;
        return;
    }
    next->series++;
    next->moves_left = next->series;
    next->en_passant = empty_squares(next, next->passed_squares);
    next->passed_squares = 0;
}

Position play_move(const Position *position, Move move) {
    Position next = *position;
    int side = position->side;
    int piece = make_piece(moving_type(position, move), side);
    int captured = captured_type(position, move);
    bool irreversible = type_of(piece) == PAWN || captured || move.kind == DROP;

    next.key ^= state_key(position);
    if (move.kind == CASTLING) {
        castle(&next, move);
    } else {
        put_piece(&next, move.from, EMPTY);
        put_piece(&next, move.to, move.promotion ? make_piece(move.promotion, side) : piece);
    }
    if (position->variant == CRAZYHOUSE)
        update_hands(&next, position, move);
    if (move.kind == EN_PASSANT)
        put_piece(&next, move.to - forward(side), EMPTY);
    if (type_of(piece) == KING)
        next.king_square[side] = move.to;

    next.side = !side;
    if (position->castling_rights)
        next.castling_rights &= ~(lost_rights(position, move.from) | lost_rights(position, move.to));
    next.en_passant = move.kind == DOUBLE_PUSH ? square_bit(move.from + forward(side)) : 0;
    next.halfmove_clock = irreversible ? 0 : position->halfmove_clock + 1;
    next.last_captured = captured;
    next.previous_move = position->last_move;
    next.last_move = move;
    if (position->variant == THREE_CHECK && in_check(&next))
        next.checks_left[side]--;
    if (position->variant == PROGRESSIVE)
        continue_series(&next, move);
    next.key ^= state_key(&next);
    return next;
}

static void fill_hands(Position *position, const char *letters) {
    position->variant = CRAZYHOUSE;

    for (; *letters && *letters != ' '; letters++) {
        const char *letter = strchr(PIECE_LETTERS, *letters);
        int piece = letter ? letter - PIECE_LETTERS : EMPTY;

        if (type_of(piece) >= PAWN && type_of(piece) <= QUEEN)
            change_hand(position, color_of(piece), type_of(piece), 1);
    }
}

static void place_pieces(Position *position, const char *placement) {
    int file = 0;
    int rank = 7;

    for (; *placement && *placement != ' '; placement++) {
        const char *letter = strchr(PIECE_LETTERS, *placement);

        if (*placement == '[' || (*placement == '/' && rank == 0)) {
            fill_hands(position, placement + 1);
            return;
        }
        if (*placement == '/') {
            file = 0;
            rank--;
        } else if (*placement == '~' && file > 0) {
            position->promoted |= square_bit(make_square(file - 1, rank));
        } else if (*placement >= '1' && *placement <= '8') {
            file += *placement - '0';
        } else if (letter && *letter != '.' && file < 8 && rank >= 0) {
            int square = make_square(file, rank);
            int piece = letter - PIECE_LETTERS;

            put_piece(position, square, piece);
            if (type_of(piece) == KING)
                position->king_square[color_of(piece)] = square;
            file++;
        }
    }
}

static int find_castling_rook(const Position *position, int color, char letter) {
    int rook = make_piece(ROOK, color);
    int first = make_square(FILE_A, home_rank(color));
    int last = make_square(FILE_H, home_rank(color));
    int king = position->king_square[color];

    if (letter >= 'a' && letter <= 'h') {
        int square = first + letter - 'a';
        return position->board[square] == rook ? square : NO_SQUARE;
    }
    if (letter == 'k')
        for (int square = last; square > king; square--)
            if (position->board[square] == rook)
                return square;
    if (letter == 'q')
        for (int square = first; square < king; square++)
            if (position->board[square] == rook)
                return square;
    return NO_SQUARE;
}

static void parse_castling(Position *position, const char *text) {
    for (; *text; text++) {
        int color = isupper((unsigned char)*text) ? WHITE : BLACK;
        int king = position->king_square[color];
        int rook = find_castling_rook(position, color, tolower((unsigned char)*text));

        if (rook == NO_SQUARE || rank_of(king) != home_rank(color))
            continue;

        int wing = rook > king ? KINGSIDE : QUEENSIDE;
        position->castling_rooks[color][wing] = rook;
        position->castling_rights |= castling_right(color, wing);
    }
}

static uint64_t parse_en_passant(const char *text) {
    uint64_t squares = 0;

    for (; text[0] >= 'a' && text[0] <= 'h' && text[1] >= '1' && text[1] <= '8'; text += 2)
        squares |= square_bit(make_square(text[0] - 'a', text[1] - '1'));
    return squares;
}

static void parse_checks(Position *position, const char *fen) {
    int white = CHECKS_TO_WIN;
    int black = CHECKS_TO_WIN;
    int white_given;
    int black_given;
    const char *plus = strchr(fen, '+');

    if (plus && sscanf(plus, "+%d+%d", &white_given, &black_given) == 2) {
        white -= white_given;
        black -= black_given;
    } else if (plus) {
        sscanf(plus - 1, "%d+%d", &white, &black);
    }
    position->checks_left[WHITE] = max(0, min(white, CHECKS_TO_WIN));
    position->checks_left[BLACK] = max(0, min(black, CHECKS_TO_WIN));
}

static void parse_series(Position *position, int series, int moves_left) {
    position->series = max(1, series);
    position->moves_left = moves_left > 0 ? min(moves_left, position->series) : position->series;
    if (position->moves_left < position->series) {
        position->passed_squares = position->en_passant;
        position->en_passant = 0;
    }
}

void set_position(Position *position, const char *fen, int variant) {
    char side = 'w';
    char castling[8] = "-";
    char en_passant[17] = "-";
    char checks[8];
    int halfmove_clock = 0;
    int move_number = 1;
    int moves_left = 0;

    memset(position, 0, sizeof *position);
    position->variant = variant;
    place_pieces(position, fen);
    sscanf(fen, "%*s %c %7s %16s %d %d %d", &side, castling, en_passant, &halfmove_clock, &move_number, &moves_left);
    if (sscanf(fen, "%*s %*s %*s %*s %7s", checks) == 1 && strchr(checks, '+'))
        sscanf(fen, "%*s %*s %*s %*s %*s %d", &halfmove_clock);

    position->side = side == 'b' ? BLACK : WHITE;
    parse_castling(position, castling);
    position->en_passant = parse_en_passant(en_passant);
    position->halfmove_clock = halfmove_clock;
    if (position->variant == THREE_CHECK)
        parse_checks(position, fen);
    if (position->variant == PROGRESSIVE)
        parse_series(position, move_number, moves_left);
    position->key ^= state_key(position);
}

bool same_move(Move a, Move b) {
    return a.from == b.from && a.to == b.to && a.promotion == b.promotion && a.kind == b.kind;
}

char *move_to_string(const Position *position, Move move, bool chess960, char *text) {
    int color = rank_of(move.from) == home_rank(WHITE) ? WHITE : BLACK;
    int to = move.to;

    if (move.kind == DROP) {
        text[0] = PIECE_LETTERS[move.promotion];
        text[1] = '@';
        text[2] = 'a' + file_of(move.to);
        text[3] = '1' + rank_of(move.to);
        text[4] = '\0';
        return text;
    }
    if (chess960 && move.kind == CASTLING)
        to = position->castling_rooks[color][castling_wing(move)];

    text[0] = 'a' + file_of(move.from);
    text[1] = '1' + rank_of(move.from);
    text[2] = 'a' + file_of(to);
    text[3] = '1' + rank_of(to);
    text[4] = move.promotion ? PIECE_LETTERS[make_piece(move.promotion, BLACK)] : '\0';
    text[5] = '\0';
    return text;
}
