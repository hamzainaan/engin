#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "intuition.h"
#include "search.h"

#define MAX_BRANCHES (MAX_WIDTH * 48)
#define SEEN_SLOTS (1 << 17)
#define MAX_CANDIDATES 12
#define NO_CANDIDATE (-1)
#define SURVIVORS 4
#define POOL_SIZE (2 * MAX_CANDIDATES)
#define MAX_REFUTATIONS 48
#define ATTEMPTS_PER_WIDTH 16
#define MATE_WIDTH 8
#define CONFIRM_WIDTH 8
#define DOUBT 60
#define FINAL_WIDENING 8
#define REPLY_SHARE 6
#define SERIES_MATE (MATE_SCORE - 1)
#define LOST (1 - SERIES_MATE)

#define RING_REACH 17
#define EDGE_VALUE 905
#define COVERED_VALUE 190
#define JOINT_VALUE 163
#define BLOCKED_VALUE 181
#define TOUCH_VALUE 2552
#define PROMOTION_VALUE 332
#define PROMOTION_BASE 94

#define ATTACK_WEIGHT 10
#define RISK_LOSS 300
#define RISK_BASE 482
#define RISK_PER_MOVE 60
#define RISK_EDGE 78
#define RISK_BLOCKED 22
#define RISK_ESCAPE 32
#define RISK_IN_CHECK 73
#define TOP_MARGIN 9
#define PAWN_STEP 60

typedef struct {
    Position position;
    Line line;
    int score;
} Series;

typedef struct {
    uint64_t key;
    int parent;
    Move move;
    int score;
    int attack;
} Branch;

typedef struct {
    Series series[MAX_WIDTH];
    Series grown[MAX_WIDTH];
    Branch branches[MAX_BRANCHES];
    int count;
    int branch_count;
} Beam;

typedef struct {
    Series series;
    int confirmed;
} Candidate;

typedef struct {
    Line lines[MAX_REFUTATIONS];
    int count;
} Refutations;

typedef enum { TO_MATE, TO_PLAN, TO_REPLY } Purpose;

static const int CLOSENESS_VALUES[7] = {0, 0, 52, 39, 94, 81, 56};
static const int PRESENCE_VALUES[7] = {0, 0, 814, 708, -109, 3302, 0};
static const int SERIES_VALUES[7] = {0, 100, 300, 320, 450, 900, 0};

static const int RISK_PRESENCE[7] = {0, 0, -5, 50, 100, 330, 0};
static const int RISK_CLOSENESS[7] = {0, 0, 28, 22, 45, 30, 12};
static const int RISK_PAWNS[TOP_MARGIN + 1] = {-117, -89, -65, -38, -4, 41, 76, 113, 166, 277};

static Beam own_beam;
static Beam reply_beam;
static Beam mate_beam;
static uint64_t seen_keys[SEEN_SLOTS];
static uint32_t seen_marks[SEEN_SLOTS];
static uint32_t seen_mark;
static Candidate pool[POOL_SIZE + 1];
static int pool_count;
static int pool_limit;
static int pool_margin;
static Refutations refutations;
static int mate_width;
static Line plan;
static uint64_t plan_key;

static int king_distance(int a, int b) {
    return max(abs(file_of(a) - file_of(b)), abs(rank_of(a) - rank_of(b)));
}

static int next_square(int square) {
    return (square + 9) & ~8;
}

static void hit(int *hits, int distance) {
    if (distance >= -RING_REACH && distance <= RING_REACH)
        hits[distance + RING_REACH]++;
}

static void hit_steps(const int *steps, int square, int king, int *hits) {
    for (int i = 0; i < 8; i++)
        hit(hits, square + steps[i] - king);
}

static void hit_lines(const Position *position, const int *steps, int square, int king, int *hits) {
    for (int i = 0; i < 4; i++) {
        int target = square + steps[i];
        for (; on_board(target) && !position->board[target]; target += steps[i])
            hit(hits, target - king);
        if (on_board(target))
            hit(hits, target - king);
    }
}

static void hit_squares(const Position *position, int square, int king, int *hits) {
    int piece = position->board[square];
    int up = forward(color_of(piece));

    switch (type_of(piece)) {
        case PAWN:
            hit(hits, square + up - 1 - king);
            hit(hits, square + up + 1 - king);
            break;
        case KNIGHT: hit_steps(KNIGHT_STEPS, square, king, hits); break;
        case BISHOP: hit_lines(position, BISHOP_STEPS, square, king, hits); break;
        case ROOK: hit_lines(position, ROOK_STEPS, square, king, hits); break;
        case QUEEN:
            hit_lines(position, BISHOP_STEPS, square, king, hits);
            hit_lines(position, ROOK_STEPS, square, king, hits);
            break;
        case KING: hit_steps(KING_STEPS, square, king, hits); break;
    }
}

static int attack_of_piece(int type, int square, int king, int rank, int moves) {
    if (type != PAWN)
        return (7 - king_distance(square, king)) * CLOSENESS_VALUES[type] + PRESENCE_VALUES[type];
    if (7 - rank > moves)
        return 0;
    return max(0, rank - 3) * PROMOTION_VALUE + PROMOTION_BASE;
}

static int attack_on_king(const Position *position, int attacker, int moves) {
    int king = position->king_square[!attacker];
    int hits[2 * RING_REACH + 1] = {0};
    int attack = 0;

    for (int square = 0; square < 128; square = next_square(square)) {
        int piece = position->board[square];
        if (!piece || color_of(piece) != attacker)
            continue;
        hit_squares(position, square, king, hits);
        attack += attack_of_piece(type_of(piece), square, king, relative_rank(rank_of(square), attacker), moves);
    }

    if (hits[RING_REACH])
        attack += TOUCH_VALUE;
    for (int i = 0; i < 8; i++) {
        int escape = king + KING_STEPS[i];
        int attackers = hits[KING_STEPS[i] + RING_REACH];
        if (!on_board(escape))
            attack += EDGE_VALUE;
        else if (attackers)
            attack += COVERED_VALUE + (attackers - 1) * JOINT_VALUE;
        else if (position->board[escape] && color_of(position->board[escape]) != attacker)
            attack += BLOCKED_VALUE;
    }
    return attack;
}

static int count_value(const Position *position, int side) {
    int value = 0;

    for (int square = 0; square < 128; square = next_square(square)) {
        int piece = position->board[square];
        if (!piece)
            continue;
        int worth = SERIES_VALUES[type_of(piece)];
        if (type_of(piece) == PAWN)
            worth += (relative_rank(rank_of(square), color_of(piece)) - 1) * PAWN_STEP;
        value += color_of(piece) == side ? worth : -worth;
    }
    return value;
}

static int count_advances(const Position *position, int side) {
    int value = 0;

    for (int square = 0; square < 128; square = next_square(square)) {
        int piece = position->board[square];
        if (type_of(piece) != PAWN)
            continue;
        int advance = (relative_rank(rank_of(square), color_of(piece)) - 1) * PAWN_STEP;
        value += color_of(piece) == side ? advance : -advance;
    }
    return value;
}

static int moves_to_promote(int rank) {
    return rank == 1 ? 5 : 7 - rank;
}

static int mate_risk(const Position *position, int attacker, int moves) {
    int king = position->king_square[!attacker];
    int hits[2 * RING_REACH + 1] = {0};
    int risk = RISK_BASE - moves * RISK_PER_MOVE;

    for (int square = 0; square < 128; square = next_square(square)) {
        int piece = position->board[square];
        if (!piece || color_of(piece) != attacker)
            continue;
        int type = type_of(piece);
        int spare = moves - moves_to_promote(relative_rank(rank_of(square), attacker));
        hit_squares(position, square, king, hits);
        if (type == PAWN)
            risk += RISK_PAWNS[max(0, min(spare + 1, TOP_MARGIN))];
        else
            risk += RISK_PRESENCE[type] + (7 - king_distance(square, king)) * RISK_CLOSENESS[type];
    }
    for (int i = 0; i < 8; i++) {
        int escape = king + KING_STEPS[i];
        if (!on_board(escape))
            risk += RISK_EDGE;
        else if (hits[KING_STEPS[i] + RING_REACH])
            continue;
        else if (position->board[escape] && color_of(position->board[escape]) != attacker)
            risk += RISK_BLOCKED;
        else
            risk -= RISK_ESCAPE;
    }
    if (position->side == attacker && in_check(position))
        risk -= RISK_IN_CHECK;
    return risk;
}

static int expected_loss(const Position *position, int side) {
    int risk = mate_risk(position, !side, position->side == side ? position->series + 1 : position->series);
    return (int)(RISK_LOSS / (1 + exp(-risk / 100.0)));
}

static int assess(const Position *position, int side, int attack, Purpose purpose) {
    int score = count_value(position, side) + attack * ATTACK_WEIGHT / 1000;
    return purpose == TO_REPLY ? score : score - expected_loss(position, side);
}

void measure_series(const Position *position, int side, int *aspects) {
    aspects[PAWNS] = count_advances(position, side);
    aspects[MATERIAL] = count_value(position, side) - aspects[PAWNS];
    aspects[KINGS] = expected_loss(position, !side) - expected_loss(position, side);
}

static bool is_new(uint64_t key) {
    uint32_t slot = key % SEEN_SLOTS;

    for (; seen_marks[slot] == seen_mark; slot = (slot + 1) % SEEN_SLOTS)
        if (seen_keys[slot] == key)
            return false;
    seen_marks[slot] = seen_mark;
    seen_keys[slot] = key;
    return true;
}

static int by_score(const void *a, const void *b) {
    const Branch *first = a;
    const Branch *second = b;
    return second->score != first->score ? second->score - first->score : first->parent - second->parent;
}

static int by_attack(const void *a, const void *b) {
    const Branch *first = a;
    const Branch *second = b;
    return second->attack != first->attack ? second->attack - first->attack : first->parent - second->parent;
}

static Series extend(const Beam *beam, const Branch *branch) {
    Series series = beam->series[branch->parent];

    series.position = play_move(&series.position, branch->move);
    series.line.moves[series.line.length++] = branch->move;
    series.score = branch->score;
    return series;
}

static int keep_best(Beam *beam, int count, int width, int (*order)(const void *, const void *)) {
    qsort(beam->branches, beam->branch_count, sizeof *beam->branches, order);

    for (int i = 0; i < beam->branch_count && count < width; i++) {
        if (beam->branches[i].parent == NO_SQUARE)
            continue;
        beam->grown[count++] = extend(beam, &beam->branches[i]);
        beam->branches[i].parent = NO_SQUARE;
    }
    return count;
}

static void step_forward(Beam *beam, int width, Purpose purpose) {
    int count = 0;

    if (purpose != TO_MATE)
        count = keep_best(beam, 0, (width + 1) / 2, by_score);
    beam->count = keep_best(beam, count, width, by_attack);
    memcpy(beam->series, beam->grown, beam->count * sizeof *beam->series);
}

static bool branch_out(Beam *beam, int parent, Purpose purpose, Line *mate) {
    const Position *position = &beam->series[parent].position;
    int side = position->side;
    bool last = position->moves_left == 1;
    MoveList list;

    generate_safe_moves(position, &list);
    for (int i = 0; i < list.count && beam->branch_count < MAX_BRANCHES; i++) {
        Move move = list.items[i].move;
        Position next = play_move(position, move);

        count_node();
        if (stopped)
            return false;
        if (next.side != side && is_checkmate(&next)) {
            *mate = beam->series[parent].line;
            mate->moves[mate->length++] = move;
            return true;
        }
        if ((next.side != side && !last) || (last && purpose == TO_MATE) || !is_new(next.key))
            continue;

        int attack = attack_on_king(&next, side, next.moves_left);
        int score = purpose == TO_MATE ? attack : assess(&next, side, attack, purpose);
        beam->branches[beam->branch_count++] = (Branch){next.key, parent, move, score, attack};
    }
    return false;
}

static bool grow_series(Beam *beam, const Position *position, int width, Purpose purpose, Line *mate) {
    beam->series[0] = (Series){.position = *position};
    beam->count = 1;

    for (int left = min(position->moves_left, MAX_PLY - 1); left > 0; left--) {
        beam->branch_count = 0;
        seen_mark++;
        for (int parent = 0; parent < beam->count; parent++) {
            if (branch_out(beam, parent, purpose, mate))
                return true;
            if (stopped)
                return false;
        }
        if (!beam->branch_count)
            return false;
        if (left > 1)
            step_forward(beam, left == 2 && purpose == TO_MATE ? min(width * FINAL_WIDENING, MAX_WIDTH) : width, purpose);
    }
    qsort(beam->branches, beam->branch_count, sizeof *beam->branches, by_score);
    return false;
}

static bool find_mate(const Position *position, int width, Line *mate) {
    return grow_series(&mate_beam, position, max(1, min(width, MAX_WIDTH)), TO_MATE, mate);
}

static bool has_move(const Position *position, Move move) {
    MoveList list;

    generate_safe_moves(position, &list);
    for (int i = 0; i < list.count; i++)
        if (same_move(list.items[i].move, move))
            return true;
    return false;
}

static bool line_mates(const Position *position, const Line *line) {
    Position current = *position;
    int side = position->side;

    for (int i = 0; i < line->length; i++) {
        if (current.side != side || !has_move(&current, line->moves[i]))
            return false;
        current = play_move(&current, line->moves[i]);
        count_node();
    }
    return current.side != side && is_checkmate(&current);
}

static void remember_refutation(int index, const Line *line) {
    Line refutation = *line;

    if (index == refutations.count)
        refutations.count = min(refutations.count + 1, MAX_REFUTATIONS);
    index = min(index, MAX_REFUTATIONS - 1);
    memmove(refutations.lines + 1, refutations.lines, index * sizeof *refutations.lines);
    refutations.lines[0] = refutation;
}

static bool is_refuted(const Position *position, int width) {
    Line mate;

    for (int i = 0; i < refutations.count; i++) {
        if (!line_mates(position, &refutations.lines[i]))
            continue;
        remember_refutation(i, &refutations.lines[i]);
        return true;
    }
    if (!find_mate(position, width, &mate))
        return false;
    remember_refutation(refutations.count, &mate);
    return true;
}

static int score_after_reply(const Candidate *candidate, int width) {
    const Position *position = &candidate->series.position;
    Line mate;

    if (candidate->confirmed < width && is_refuted(position, width))
        return LOST;
    if (stopped)
        return 0;
    if (grow_series(&reply_beam, position, max(2, width / REPLY_SHARE), TO_REPLY, &mate))
        return LOST;
    if (stopped || !reply_beam.branch_count)
        return 0;
    return -reply_beam.branches[0].score;
}

static bool is_better(const Candidate *a, const Candidate *b) {
    if (a->series.score != b->series.score)
        return a->series.score > b->series.score;
    return a->series.score == LOST && a->confirmed > b->confirmed;
}

static void rank_pool(void) {
    for (int i = 1; i < pool_count; i++) {
        Candidate current = pool[i];
        int j = i;
        for (; j > 0 && is_better(&current, &pool[j - 1]); j--)
            pool[j] = pool[j - 1];
        pool[j] = current;
    }
    pool_count = min(pool_count, pool_limit);
}

static bool in_pool(uint64_t key) {
    for (int i = 0; i < pool_count; i++)
        if (pool[i].series.position.key == key)
            return true;
    return false;
}

static void verify_pool(int width) {
    for (int i = 0; i < pool_count; i++) {
        if (pool[i].series.score == LOST)
            continue;
        int score = score_after_reply(&pool[i], width);
        if (stopped)
            return;
        pool[i].series.score = score;
        pool[i].confirmed = max(pool[i].confirmed, width);
    }
}

static void explore_branches(int width) {
    int attempts = min(own_beam.branch_count, width * ATTEMPTS_PER_WIDTH);
    int survivors = 0;

    for (int i = 0; i < attempts && survivors < SURVIVORS; i++) {
        if (in_pool(own_beam.branches[i].key))
            continue;
        Candidate candidate = {.series = extend(&own_beam, &own_beam.branches[i])};
        candidate.series.score = score_after_reply(&candidate, width);
        candidate.confirmed = width;
        if (stopped)
            return;
        bool survived = candidate.series.score > LOST;
        survivors += survived;
        if (survived || pool_count < pool_limit)
            pool[pool_count++] = candidate;
        if (pool_count == POOL_SIZE)
            rank_pool();
    }
}

static int next_unconfirmed(int width) {
    for (int i = 0; i < pool_count && pool[i].series.score > LOST; i++) {
        if (pool[0].series.score - pool[i].series.score > pool_margin)
            break;
        if (pool[i].confirmed < width)
            return i;
    }
    return NO_CANDIDATE;
}

static void confirm_best(int width) {
    int index;

    rank_pool();
    while ((index = next_unconfirmed(width)) != NO_CANDIDATE) {
        bool refuted = is_refuted(&pool[index].series.position, width);
        if (stopped)
            return;
        pool[index].confirmed = width;
        if (refuted)
            pool[index].series.score = LOST;
        rank_pool();
    }
}

static double familiarity(const Position *position, Move move) {
    IntuitionContext context = create_intuition(position);
    MoveList legal;
    double total = 0;
    double own = 0;

    generate_legal_moves(position, &legal);
    for (int i = 0; i < legal.count; i++) {
        MoveView view = view_move(&context, legal.items[i].move);
        double appeal = intuition_score(&view, options.elo);
        total += exp(appeal);
        if (same_move(legal.items[i].move, move))
            own = appeal;
    }
    return own - log(total);
}

static double series_appeal(const Series *series, const int *criteria) {
    const Line *line = &series->line;
    Position position = game.position;
    double appeal = 0;

    for (int i = 0; i < line->length; i++) {
        appeal += familiarity(&position, line->moves[i]) / line->length;
        position = play_move(&position, line->moves[i]);
    }
    return appeal + style_appeal(criteria, &position, line->moves[0]);
}

static int cautious_score(const Candidate *candidate) {
    int score = candidate->series.score;

    if (score <= LOST || score >= SERIES_MATE)
        return score;
    return score - (int)(DOUBT * log2((double)MAX_WIDTH / candidate->confirmed));
}

static void rank_series(RootMove *roots, int count) {
    for (int i = 1; i < count; i++) {
        RootMove current = roots[i];
        int j = i;
        for (; j > 0 && roots[j - 1].score < current.score; j--)
            roots[j] = roots[j - 1];
        roots[j] = current;
    }
}

static int report_mate(RootMove *roots, const Line *mate) {
    roots[0] = (RootMove){.line = *mate, .score = SERIES_MATE};
    return 1;
}

static int report_pool(RootMove *roots) {
    int criteria[CRITERIA_COUNT];

    rank_pool();
    measure_criteria(&game.position, engine_side, criteria);
    for (int i = 0; i < pool_count; i++) {
        roots[i].line = pool[i].series.line;
        roots[i].score = cautious_score(&pool[i]);
        roots[i].appeal = series_appeal(&pool[i].series, criteria);
    }
    rank_series(roots, pool_count);
    return pool_count;
}

static bool has_plan(void) {
    return plan.length && plan_key == game.position.key;
}

void start_series(int limit, int margin) {
    pool_count = 0;
    pool_limit = min(limit, MAX_CANDIDATES);
    pool_margin = margin;
    refutations.count = 0;
    mate_width = 0;
    if (!has_plan())
        return;

    Series planned = {.position = game.position, .line = plan};
    for (int i = 0; i < plan.length; i++)
        planned.position = play_move(&planned.position, plan.moves[i]);
    pool[pool_count++] = (Candidate){.series = planned};
}

static void accept_draw(void) {
    const Series *stuck = &own_beam.series[0];

    if (!pool_count && !own_beam.branch_count && stuck->line.length)
        pool[pool_count++] = (Candidate){.series = *stuck, .confirmed = MAX_WIDTH};
}

static bool can_mate(int width, Line *mate) {
    width = min(width, MAX_WIDTH);
    if (width <= mate_width)
        return false;
    mate_width = width;
    return find_mate(&game.position, width, mate);
}

int search_series(RootMove *roots, int width) {
    Line mate;

    if (can_mate(width * MATE_WIDTH, &mate))
        return report_mate(roots, &mate);
    if (!stopped)
        verify_pool(width);
    if (!stopped && grow_series(&own_beam, &game.position, width, TO_PLAN, &mate))
        return report_mate(roots, &mate);
    if (!stopped)
        explore_branches(width);
    if (!stopped)
        accept_draw();
    if (!stopped)
        confirm_best(min(width * CONFIRM_WIDTH, MAX_WIDTH));
    return report_pool(roots);
}

void remember_series(const Line *line) {
    if (line->length < 2) {
        plan.length = 0;
        return;
    }

    Position next = play_move(&game.position, line->moves[0]);
    plan_key = next.key;
    plan.length = line->length - 1;
    memcpy(plan.moves, line->moves + 1, plan.length * sizeof *plan.moves);
}

bool recall_series(Move *move) {
    if (!has_plan() || (!options.limit_strength && !line_mates(&game.position, &plan)))
        return false;

    Line rest = plan;
    *move = rest.moves[0];
    remember_series(&rest);
    return true;
}
