#ifndef DEFS_H
#define DEFS_H

#include <stdbool.h>
#include <stdint.h>

#define ENGINE_VERSION "2.0.0"

#define MAX_PLY 64
#define MAX_MOVES 512
#define MAX_WIDTH 1024
#define MAX_GAME_LENGTH 2048
#define MAX_COMMAND 16384

#define MATE_SCORE 31000
#define INFINITE_SCORE 32000
#define NO_SQUARE (-1)
#define CHECKS_TO_WIN 3

#define MIN_ELO 1000
#define MAX_ELO 2800
#define MAX_MULTIPV 32

enum { WHITE, BLACK };
enum { EMPTY, PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING };
enum { STANDARD, CRAZYHOUSE, THREE_CHECK, PROGRESSIVE, VARIANT_COUNT };
enum { NORMAL_MOVE, EN_PASSANT, CASTLING, DOUBLE_PUSH, DROP };

enum { KINGSIDE, QUEENSIDE };
enum { FILE_A, FILE_B, FILE_C, FILE_D, FILE_E, FILE_F, FILE_G, FILE_H };

enum {
    D4 = 0x33, E4 = 0x34,
    D5 = 0x43, E5 = 0x44
};

typedef struct {
    uint8_t from;
    uint8_t to;
    uint8_t promotion;
    uint8_t kind;
} Move;

typedef struct {
    Move move;
    int score;
} ScoredMove;

typedef struct {
    ScoredMove items[MAX_MOVES];
    int count;
} MoveList;

typedef struct {
    uint8_t board[128];
    int side;
    int castling_rights;
    uint8_t castling_rooks[2][2];
    uint64_t en_passant;
    int halfmove_clock;
    int king_square[2];
    int last_captured;
    int variant;
    uint8_t hand[2][QUEEN + 1];
    uint64_t promoted;
    int checks_left[2];
    int series;
    int moves_left;
    uint64_t passed_squares;
    Move last_move;
    Move previous_move;
    uint64_t key;
    uint64_t colored[2];
    uint64_t typed[KING + 1];
} Position;

typedef struct {
    Position position;
    uint64_t keys[MAX_GAME_LENGTH + MAX_PLY];
    int length;
} Game;

typedef enum {
    UNDERMINING,
    OPEN_LINES,
    KNIGHT_OUTPOSTS,
    SQUARE_VACANCY,
    BISHOP_OVER_KNIGHT,
    RECAPTURING,
    OFFER_SIMPLIFICATION,
    KINGSIDE_PAWNS,
    QUEENSIDE_PAWNS,
    SIMPLIFICATION,
    KING_ACTIVITY,
    CENTER_CONTROL,
    CENTER_PAWNS,
    SEVENTH_RANK,
    AVOID_EXCHANGES,
    CRITERIA_COUNT
} Criterion;

typedef enum {
    MATERIAL,
    HANDS,
    ACTIVITY,
    PAWNS,
    KINGS,
    LOOSENESS,
    CENTER,
    CHECKS,
    EXCHANGES,
    ASPECT_COUNT
} Aspect;

typedef struct {
    const char *name;
    int compensation;
    int tastes[CRITERIA_COUNT];
} Persona;

typedef struct {
    double budget;
    double calculation;
    double intuition;
    int capture_depth;
    int knowledge;
} Level;

typedef struct {
    int multipv;
    int elo;
    bool limit_strength;
    bool human_timing;
    bool chess960;
    bool explain;
    int variant;
    const Persona *persona;
    Level level;
} Options;

typedef struct {
    double remaining;
    double increment;
    double initial;
} Clock;

typedef struct {
    double hesitation;
    bool recapture;
    bool check;
    int threat;
    int phase;
} Situation;

typedef struct {
    int depth;
    int nodes;
    long time;
    long soft_time;
    bool infinite;
    Clock clock;
} Limits;

extern const int PIECE_VALUES[7];
extern const int KNIGHT_STEPS[8];
extern const int ROOK_STEPS[4];
extern const int BISHOP_STEPS[4];
extern const int KING_STEPS[8];

extern const Persona PERSONAS[];
extern const int PERSONA_COUNT;

extern Game game;
extern Options options;

static inline bool on_board(int square) { return !(square & 0x88); }
static inline int file_of(int square) { return square & 7; }
static inline int rank_of(int square) { return square >> 4; }
static inline int make_square(int file, int rank) { return rank * 16 + file; }
static inline int make_piece(int type, int color) { return type | color << 3; }
static inline int type_of(int piece) { return piece & 7; }
static inline int color_of(int piece) { return piece >> 3; }
static inline int forward(int color) { return color == WHITE ? 16 : -16; }
static inline int relative_rank(int rank, int color) { return color == WHITE ? rank : 7 - rank; }
static inline int home_rank(int color) { return color == WHITE ? 0 : 7; }
static inline int castling_right(int color, int wing) { return 1 << (2 * color + wing); }
static inline int promotion_of(Move move) { return move.kind == DROP ? EMPTY : move.promotion; }
static inline int castling_wing(Move move) { return file_of(move.to) == FILE_G ? KINGSIDE : QUEENSIDE; }
static inline bool is_played(Move move) { return move.from != move.to || move.kind != NORMAL_MOVE; }
static inline uint64_t square_bit(int square) { return 1ULL << (rank_of(square) * 8 + file_of(square)); }
static inline int max(int a, int b) { return a > b ? a : b; }
static inline int min(int a, int b) { return a < b ? a : b; }

void init_keys(void);
void seed_random(uint64_t seed);
uint64_t random_number(void);

void set_position(Position *position, const char *fen, int variant);
Position play_move(const Position *position, Move move);
int count_attackers(const Position *position, int square, int color);
bool is_attacked(const Position *position, int square, int color);
bool in_check(const Position *position);
int cheapest_attacker(const Position *position, int square, int color, uint64_t occupied);
int exchange_gain(const Position *position, int square, int color);
int captured_type(const Position *position, Move move);
int moving_type(const Position *position, Move move);
int center_distance(int square);
bool same_move(Move a, Move b);
char *move_to_string(const Position *position, Move move, bool chess960, char *text);

void generate_safe_moves(const Position *position, MoveList *list);
void generate_legal_moves(const Position *position, MoveList *list);
bool can_give_check(const Position *position);

int evaluate(const Position *position, int engine_side);
void measure_criteria(const Position *position, int side, int *criteria);
void measure_aspects(const Position *position, int side, int *aspects);

const Persona *find_persona(const char *name);
void update_level(void);

double calmness(const Clock *clock);
double human_thinking_time(const Clock *clock, const Situation *situation);
void pause_until(long end);

void think(const Limits *limits);
void forget_plan(void);

long current_time(void);
bool stop_requested(void);
void uci_loop(void);

#endif
