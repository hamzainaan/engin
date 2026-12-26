#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "intuition.h"
#include "search.h"
#include "table.h"

#define MATE_IN_REACH (MATE_SCORE - MAX_PLY)
#define PLAN_SIZE 2
#define PLAN_APPEAL 1.0
#define STEP_COST 0.5
#define MAX_COST 5.0
#define FORCING_COST 0.7
#define MAX_REDUCTION 5.0
#define LATE_REDUCTION 0.4
#define PRUNING_MARGIN 15
#define ROOT_MARGIN 500
#define HOPELESS_GAP 6500
#define STYLE_SCALE 15
#define MAX_PROGRESS 2500
#define PROGRESS_SCALE 3000.0
#define BUDGET_STEP 2.0
#define LOST_BUDGET 3.0
#define LOST_CALCULATION 0.7
#define MATING_BUDGET 14.0
#define MATING_CALCULATION 2000.0
#define ENDLESS_BUDGET 60.0
#define FIRST_WIDTH 8
#define WIDTH_GROWTH 0.55
#define SERIES_PAUSE 600
#define EQUAL_MARGIN 20
#define VARIED_POOL 12
#define STRONG_POOL 4
#define OPENING_SERIES 3
#define OPENING_MARGIN 80
#define OPENING_CALCULATION 15.0
#define FULL_CAPTURE_DEPTH 16

typedef struct {
    Move move;
    double appeal;
    double cost;
    bool forcing;
} Candidate;

typedef struct {
    Candidate moves[MAX_MOVES];
    int count;
} CandidateList;

typedef struct {
    uint64_t key;
    Move move;
} PlannedMove;

typedef struct {
    double budget;
    double calculation;
} Ease;

static const Ease EASE[VARIANT_COUNT] = {
    [STANDARD] = {1, 1},
    [CRAZYHOUSE] = {0.5, 0.45},
    [THREE_CHECK] = {0.4, 0.45},
    [PROGRESSIVE] = {1, 0.5},
};

static const char *const ASPECT_NAMES[ASPECT_COUNT] = {
    [MATERIAL] = "material",
    [HANDS] = "hands",
    [ACTIVITY] = "activity",
    [PAWNS] = "pawns",
    [KINGS] = "kings",
    [LOOSENESS] = "looseness",
    [CENTER] = "center",
    [CHECKS] = "checks",
    [EXCHANGES] = "exchanges",
};

static const Move NO_MOVE;

static PlannedMove plan[PLAN_SIZE];
static Line best_line;
static Limits limits;
static long start_time;
static long long nodes;
static Level level;
static bool can_stop;
static int table_side;

int engine_side;
bool stopped;

void forget_plan(void) {
    for (int i = 0; i < PLAN_SIZE; i++)
        plan[i] = (PlannedMove){0};
    remember_series(&(Line){0});
}

static Move find_planned_move(void) {
    for (int i = 0; i < PLAN_SIZE; i++)
        if (plan[i].key == game.position.key)
            return plan[i].move;
    return NO_MOVE;
}

static void remember_line(PlannedMove *planned, const Line *line) {
    if (line->length < 3)
        return;

    Position after_move = play_move(&game.position, line->moves[0]);
    Position after_reply = play_move(&after_move, line->moves[1]);
    planned->key = after_reply.key;
    planned->move = line->moves[2];
}

void count_node(void) {
    nodes++;
    if (!can_stop || nodes % 1024)
        return;

    bool out_of_time = limits.time && current_time() - start_time >= limits.time;
    bool out_of_nodes = limits.nodes && nodes >= limits.nodes;
    if (out_of_time || out_of_nodes || stop_requested())
        stopped = true;
}

static void sort_candidates(CandidateList *list) {
    for (int i = 1; i < list->count; i++) {
        Candidate current = list->moves[i];
        int j = i;
        for (; j > 0 && list->moves[j - 1].appeal < current.appeal; j--)
            list->moves[j] = list->moves[j - 1];
        list->moves[j] = current;
    }
}

static void price_candidates(CandidateList *list) {
    double total = 0;

    for (int i = 0; i < list->count; i++)
        total += exp(list->moves[i].appeal);
    for (int i = 0; i < list->count; i++) {
        Candidate *candidate = &list->moves[i];
        double surprise = log(total) - candidate->appeal;
        candidate->cost = STEP_COST + fmin(surprise, candidate->forcing ? FORCING_COST : MAX_COST);
    }
}

static void list_candidates(const IntuitionContext *context, CandidateList *list) {
    MoveList legal;
    int elo = options.limit_strength ? options.elo : MAX_ELO;

    generate_legal_moves(context->position, &legal);
    for (int i = 0; i < legal.count; i++) {
        MoveView view = view_move(context, legal.items[i].move);
        list->moves[i].move = legal.items[i].move;
        list->moves[i].appeal = intuition_score(&view, elo);
        list->moves[i].forcing = view.features[MATERIAL_GAIN] > 0 || view.features[SAFE_CHECK]
                              || (view.variant == THREE_CHECK && view.features[UNSAFE_CHECK]);
    }
    list->count = legal.count;
}

static void bring_forward(Candidate *candidates, int count, Move expected) {
    for (int i = 1; i < count; i++) {
        if (!same_move(candidates[i].move, expected))
            continue;
        Candidate found = candidates[i];
        for (; i > 0; i--)
            candidates[i] = candidates[i - 1];
        candidates[0] = found;
        return;
    }
}

static void list_captures(const Position *position, MoveList *list) {
    int kept = 0;

    generate_legal_moves(position, list);
    for (int i = 0; i < list->count; i++) {
        Move move = list->items[i].move;
        int captured = captured_type(position, move);
        if (!captured && promotion_of(move) != QUEEN)
            continue;

        Position next = play_move(position, move);
        int gain = PIECE_VALUES[captured] - exchange_gain(&next, move.to, next.side);
        if (gain < 0)
            continue;

        ScoredMove capture = {move, 10 * PIECE_VALUES[captured] - PIECE_VALUES[type_of(position->board[move.from])]};
        int j = kept++;
        for (; j > 0 && list->items[j - 1].score < capture.score; j--)
            list->items[j] = list->items[j - 1];
        list->items[j] = capture;
    }
    list->count = kept;
}

bool is_checkmate(const Position *position) {
    MoveList replies;

    if (!in_check(position))
        return false;
    generate_legal_moves(position, &replies);
    return !replies.count;
}

static bool needs_one_check(const Position *position) {
    return position->variant == THREE_CHECK && position->checks_left[position->side] == 1;
}

static int search_captures(const Position *position, int alpha, int beta, int depth, int ply) {
    count_node();
    if (is_checkmate(position))
        return -MATE_SCORE + ply;
    if (needs_one_check(position) && can_give_check(position))
        return MATE_SCORE - ply - 1;

    int score = evaluate(position, engine_side);
    if (score >= beta || depth <= 0 || ply >= MAX_PLY - 1)
        return score;
    alpha = max(alpha, score);

    MoveList list;
    list_captures(position, &list);
    for (int i = 0; i < list.count; i++) {
        Position next = play_move(position, list.items[i].move);
        score = -search_captures(&next, -beta, -alpha, depth - 1, ply + 1);
        if (stopped)
            return 0;
        alpha = max(alpha, score);
        if (alpha >= beta)
            break;
    }
    return alpha;
}

static bool is_draw(const Position *position, int ply) {
    int current = game.length + ply;
    int oldest = max(0, current - position->halfmove_clock);

    if (position->halfmove_clock >= 100 && position->variant != CRAZYHOUSE)
        return true;
    for (int i = current - 2; i >= oldest; i -= 2)
        if (game.keys[i] == position->key)
            return true;
    return false;
}

static void update_line(Line *line, Move move, const Line *continuation) {
    line->moves[0] = move;
    for (int i = 0; i < continuation->length; i++)
        line->moves[i + 1] = continuation->moves[i];
    line->length = continuation->length + 1;
}

static int score_to_table(int score, int ply) {
    if (score > MATE_IN_REACH)
        return score + ply;
    return score < -MATE_IN_REACH ? score - ply : score;
}

static int score_from_table(int score, int ply) {
    if (score > MATE_IN_REACH)
        return score - ply;
    return score < -MATE_IN_REACH ? score + ply : score;
}

static bool settles(int bound, int score, int alpha, int beta) {
    if (bound == LOWER_BOUND)
        return score >= beta;
    if (bound == UPPER_BOUND)
        return score <= alpha;
    return true;
}

static void remember_candidates(uint64_t key, const CandidateList *list, int worst_threat) {
    Policy *policy = policy_slot(key);

    if (!policy || list->count > CACHED_MOVES)
        return;
    policy->key = key;
    policy->worst_threat = worst_threat;
    policy->count = list->count;
    for (int i = 0; i < list->count; i++)
        policy->moves[i] = (CachedMove){list->moves[i].move, list->moves[i].cost, list->moves[i].forcing};
}

static void recall_candidates(const Policy *policy, CandidateList *list) {
    list->count = policy->count;
    for (int i = 0; i < list->count; i++) {
        list->moves[i].move = policy->moves[i].move;
        list->moves[i].cost = policy->moves[i].cost;
        list->moves[i].forcing = policy->moves[i].forcing;
    }
}

static int search(const Position *position, int alpha, int beta, double budget, int ply, Line *line) {
    line->length = 0;
    game.keys[game.length + ply] = position->key;
    if (is_draw(position, ply))
        return 0;

    bool checked = in_check(position);
    if ((budget <= 0 && !checked) || ply >= MAX_PLY - 1)
        return search_captures(position, alpha, beta, level.capture_depth, ply);

    count_node();

    uint64_t key = table_key(position);
    const Entry *entry = table_probe(key);
    Move remembered = entry ? entry->move : NO_MOVE;
    if (entry && beta - alpha == 1 && entry->budget >= budget) {
        int score = score_from_table(entry->score, ply);
        if (settles(entry->bound, score, alpha, beta))
            return score;
    }

    uint64_t cache_key = policy_key(position);
    const Policy *policy = policy_probe(cache_key);
    IntuitionContext context;
    if (!policy)
        context = create_intuition(position);
    int worst_threat = policy ? policy->worst_threat : context.worst_threat;
    int calm_score = evaluate(position, engine_side) - worst_threat;
    int safe_score = calm_score - (int)(PRUNING_MARGIN * budget);
    bool mate_expected = beta < -MATE_IN_REACH;
    if (!checked && !mate_expected && safe_score >= beta)
        return calm_score;

    CandidateList list;
    Candidate *candidates = list.moves;
    if (policy) {
        recall_candidates(policy, &list);
    } else {
        list_candidates(&context, &list);
        if (!list.count)
            return checked ? -MATE_SCORE + ply : 0;
        price_candidates(&list);
        sort_candidates(&list);
        remember_candidates(cache_key, &list, worst_threat);
    }

    int original_alpha = alpha;
    double cheapest = candidates[0].cost;
    int considered = 1;
    while (considered < list.count && (checked || candidates[considered].cost <= budget))
        considered++;

    int best_score = -INFINITE_SCORE;
    if (considered < list.count) {
        best_score = safe_score;
        alpha = max(alpha, best_score);
    }
    if (ply < best_line.length)
        bring_forward(candidates, considered, best_line.moves[ply]);
    bring_forward(candidates, considered, remembered);

    for (int i = 0; i < considered; i++) {
        Line continuation;
        Move move = candidates[i].move;
        Position next = play_move(position, move);
        int score = alpha + 1;
        double reduction = fmin(candidates[i].cost, MAX_REDUCTION) + LATE_REDUCTION * log(1 + i);

        if (i > 0)
            score = -search(&next, -alpha - 1, -alpha, budget - reduction, ply + 1, &continuation);
        if (!stopped && score > alpha)
            score = -search(&next, -beta, -alpha, budget - cheapest, ply + 1, &continuation);

        if (stopped)
            return 0;
        best_score = max(best_score, score);
        if (score > alpha) {
            alpha = score;
            update_line(line, move, &continuation);
        }
        if (alpha >= beta)
            break;
    }

    int bound = best_score >= beta ? LOWER_BOUND : best_score > original_alpha ? EXACT_BOUND : UPPER_BOUND;
    Move best_move = line->length ? line->moves[0] : NO_MOVE;
    table_store(key, best_move, budget, score_to_table(best_score, ply), bound);
    return best_score;
}

double style_appeal(const int *before, const Position *after, Move move) {
    int criteria[CRITERIA_COUNT];
    double appeal = 0;

    measure_criteria(after, engine_side, criteria);
    if (game.position.last_captured && move.to == game.position.last_move.to)
        criteria[RECAPTURING] += STYLE_SCALE;
    for (int i = 0; i < CRITERIA_COUNT; i++)
        appeal += options.persona->tastes[i] / 100.0 * (criteria[i] - before[i]);
    return appeal / STYLE_SCALE;
}

static int list_root_moves(RootMove *roots) {
    CandidateList list;
    int criteria[CRITERIA_COUNT];
    Move planned = find_planned_move();

    IntuitionContext context = create_intuition(&game.position);
    list_candidates(&context, &list);
    measure_criteria(&game.position, engine_side, criteria);
    for (int i = 0; i < list.count; i++) {
        Position next = play_move(&game.position, list.moves[i].move);
        list.moves[i].appeal += style_appeal(criteria, &next, list.moves[i].move);
        if (same_move(list.moves[i].move, planned))
            list.moves[i].appeal += PLAN_APPEAL;
    }

    price_candidates(&list);
    sort_candidates(&list);
    for (int i = 0; i < list.count; i++) {
        roots[i].appeal = list.moves[i].appeal;
        roots[i].cost = list.moves[i].cost;
        roots[i].score = -INFINITE_SCORE;
        roots[i].line.moves[0] = list.moves[i].move;
        roots[i].line.length = 1;
    }
    return list.count;
}

static void move_up(RootMove *roots, int index) {
    RootMove current = roots[index];

    for (; index > 0 && roots[index - 1].score < current.score; index--)
        roots[index] = roots[index - 1];
    roots[index] = current;
}

static void search_root(RootMove *roots, int count, double budget) {
    double cheapest = INFINITY;
    int margin = options.limit_strength ? (int)fmin(ROOT_MARGIN, HOPELESS_GAP / level.calculation) : 0;

    for (int i = 0; i < count; i++)
        cheapest = fmin(cheapest, roots[i].cost);

    for (int i = 0; i < count; i++) {
        Line continuation;
        Move move = roots[i].line.moves[0];
        Position next = play_move(&game.position, move);
        int rival = min(i, options.multipv) - 1;
        int alpha = i < options.multipv ? -INFINITE_SCORE : max(-INFINITE_SCORE, roots[rival].score - margin);
        double remaining = budget - (i == 0 ? cheapest : roots[i].cost);
        int score = -search(&next, -INFINITE_SCORE, -alpha, remaining, 1, &continuation);

        if (!stopped && i > 0 && score > roots[0].score)
            score = -search(&next, -INFINITE_SCORE, -alpha, budget - cheapest, 1, &continuation);
        if (stopped)
            return;
        roots[i].score = score;
        update_line(&roots[i].line, move, &continuation);
        move_up(roots, i);
    }
}

static void print_score(int score) {
    if (score > MATE_IN_REACH)
        printf(" score mate %d", (MATE_SCORE - score + 1) / 2);
    else if (score < -MATE_IN_REACH)
        printf(" score mate %d", -(MATE_SCORE + score) / 2);
    else
        printf(" score cp %d", score);
}

static void print_line(const Line *line) {
    char text[6];

    printf(" pv");
    for (int i = 0; i < line->length; i++)
        printf(" %s", move_to_string(&game.position, line->moves[i], options.chess960, text));
    printf("\n");
}

static void print_root_move(const RootMove *root, int depth, int number) {
    printf("info depth %d multipv %d", depth, number);
    print_score(root->score);
    printf(" nodes %lld time %ld", nodes, current_time() - start_time);
    print_line(&root->line);
}

static double progress_towards_mate(int score) {
    double distance = (double)(MATE_SCORE - abs(score)) / (2 * MAX_PLY);
    return score > 0 ? 1 - distance : distance - 1;
}

static double winning_chance(int score) {
    double progress = abs(score) > MATE_IN_REACH ? progress_towards_mate(score)
                                                 : max(-MAX_PROGRESS, min(score, MAX_PROGRESS)) / PROGRESS_SCALE;
    return 1 / (1 + exp(-score / 272.0)) + progress;
}

static double random_mood(void) {
    double uniform = (random_number() % 1000000 + 0.5) / 1000000;
    return -log(-log(uniform));
}

static double preference(const RootMove *root) {
    return level.calculation * winning_chance(root->score) + level.intuition * root->appeal;
}

static int choose_move(const RootMove *roots, int count) {
    int chosen = 0;
    double best = -INFINITY;

    if (!options.limit_strength)
        return 0;

    for (int i = 0; i < count; i++) {
        double wish = preference(&roots[i]) + random_mood();
        if (wish > best) {
            best = wish;
            chosen = i;
        }
    }
    return chosen;
}

static void explain_candidates(const RootMove *roots, int count, int chosen, bool open_choice) {
    double strongest = -INFINITY;
    double total = 0;

    for (int i = 0; i < count; i++)
        strongest = fmax(strongest, preference(&roots[i]));
    for (int i = 0; i < count; i++)
        total += exp(preference(&roots[i]) - strongest);

    for (int i = 0; i < count; i++) {
        double chance = open_choice ? exp(preference(&roots[i]) - strongest) / total : i == chosen;
        int share = (int)lround(100 * chance);
        if (!share && i != 0 && i != chosen)
            continue;
        printf("info string %s share %d", i == chosen ? "choice" : "candidate", share);
        print_score(roots[i].score);
        print_line(&roots[i].line);
    }
}

static Position foreseen_position(const Line *line) {
    bool series = game.position.variant == PROGRESSIVE;
    bool trade = captured_type(&game.position, line->moves[0]);
    Position position = play_move(&game.position, line->moves[0]);

    for (int i = 1; i < line->length && (series || (trade && captured_type(&position, line->moves[i]))); i++)
        position = play_move(&position, line->moves[i]);
    return position;
}

static void explain_position(const Line *line) {
    Position position = foreseen_position(line);
    int aspects[ASPECT_COUNT] = {0};

    if (position.variant == PROGRESSIVE)
        measure_series(&position, engine_side, aspects);
    else
        measure_aspects(&position, engine_side, aspects);

    printf("info string view");
    for (int i = 0; i < ASPECT_COUNT; i++)
        printf(" %s %d", ASPECT_NAMES[i], aspects[i]);
    printf("\n");
}

static void explain(const RootMove *roots, int count, int chosen, bool open_choice) {
    explain_candidates(roots, count, chosen, open_choice);
    explain_position(&roots[chosen].line);
}

static double hesitation(const RootMove *roots, int count) {
    double total = 0;
    double entropy = 0;

    for (int i = 0; i < count; i++)
        total += exp(roots[i].appeal);
    for (int i = 0; i < count; i++) {
        double chance = exp(roots[i].appeal) / total;
        entropy -= chance * log(chance + 1e-9);
    }
    return entropy;
}

static long plan_pause(const RootMove *roots, int count) {
    if (limits.infinite)
        return LONG_MAX / 2;
    if (!options.limit_strength || !options.human_timing || limits.clock.remaining <= 0)
        return 0;

    IntuitionContext context = create_intuition(&game.position);
    Situation situation = {
        .hesitation = hesitation(roots, count),
        .recapture = game.position.last_captured != EMPTY,
        .check = in_check(&game.position),
        .threat = context.worst_threat,
        .phase = context.phase,
    };
    return (long)(1000 * human_thinking_time(&limits.clock, &situation));
}

static bool is_lone_king(const Position *position, int color) {
    if (position->variant == CRAZYHOUSE)
        return false;
    for (int square = 0; square < 128; square++) {
        int piece = position->board[square];
        if (on_board(square) && piece && type_of(piece) != KING && color_of(piece) == color)
            return false;
    }
    return true;
}

static Level level_under_pressure(void) {
    Level pressed = options.level;
    double stress = 1 - calmness(&limits.clock);

    pressed.budget = fmax(1, pressed.budget - LOST_BUDGET * stress);
    pressed.calculation *= 1 - LOST_CALCULATION * stress;
    pressed.budget *= EASE[game.position.variant].budget;
    pressed.calculation *= EASE[game.position.variant].calculation;
    if (!options.limit_strength)
        pressed.capture_depth = FULL_CAPTURE_DEPTH;
    if (is_lone_king(&game.position, !game.position.side)) {
        pressed.budget = fmax(pressed.budget, MATING_BUDGET);
        pressed.calculation = fmax(pressed.calculation, MATING_CALCULATION);
    }
    return pressed;
}

static void print_root_moves(const RootMove *roots, int count, int depth) {
    for (int i = 0; i < min(count, options.multipv); i++)
        print_root_move(&roots[i], depth, i + 1);
}

static bool out_of_patience(int depth) {
    bool soft_limit_passed = limits.time && current_time() - start_time > limits.soft_time;
    return stopped || soft_limit_passed || (limits.depth && depth >= limits.depth);
}

static bool is_opening_series(void) {
    return game.position.series <= OPENING_SERIES;
}

static int series_margin(void) {
    return is_opening_series() ? OPENING_MARGIN : EQUAL_MARGIN;
}

static bool is_series_start(void) {
    return game.position.moves_left == game.position.series;
}

static int choose_series(const RootMove *roots, int count) {
    int equal = 1;

    if (!is_series_start())
        return 0;
    if (options.limit_strength) {
        if (is_opening_series())
            level.calculation = fmin(level.calculation, OPENING_CALCULATION);
        return choose_move(roots, count);
    }
    if (roots[0].score < -MATE_IN_REACH)
        return 0;
    while (equal < count && roots[0].score - roots[equal].score <= series_margin())
        equal++;
    return random_number() % equal;
}

static Move decide_series(void) {
    static RootMove roots[MAX_MOVES];
    Move planned;
    int count = 0;
    int full_width = options.limit_strength ? (int)fmin(MAX_WIDTH, exp2(level.budget * WIDTH_GROWTH)) : MAX_WIDTH;

    if (recall_series(&planned)) {
        pause_until(start_time + (options.human_timing && limits.clock.remaining > 0 ? SERIES_PAUSE : 0));
        return planned;
    }

    start_series(options.limit_strength || is_opening_series() ? VARIED_POOL : STRONG_POOL, series_margin());
    for (int width = min(FIRST_WIDTH, full_width), depth = 1;; width = min(2 * width, full_width), depth++) {
        int found = search_series(roots, width);
        count = found ? found : count;
        if (!stopped)
            print_root_moves(roots, count, depth);
        can_stop = true;
        if (!count || roots[0].score > MATE_IN_REACH || width == full_width || stopped || (limits.depth && depth >= limits.depth))
            break;
    }
    if (!count)
        return NO_MOVE;

    int chosen = choose_series(roots, count);
    if (options.explain)
        explain(roots, count, chosen, options.limit_strength && is_series_start());
    remember_series(&roots[chosen].line);
    if (!stopped)
        pause_until(start_time + plan_pause(roots, count));
    return roots[chosen].line.moves[0];
}

static Move decide(const Limits *requested) {
    static RootMove roots[MAX_MOVES];

    limits = *requested;
    start_time = current_time();
    nodes = 0;
    engine_side = game.position.side;
    can_stop = false;
    stopped = false;
    best_line.length = 0;

    table_prepare();
    if (table_side != engine_side)
        table_clear();
    table_side = engine_side;

    level = level_under_pressure();
    if (game.position.variant == PROGRESSIVE)
        return decide_series();

    int count = list_root_moves(roots);
    if (!count)
        return NO_MOVE;

    long pause = plan_pause(roots, count);
    double full_budget = options.limit_strength ? level.budget : ENDLESS_BUDGET;
    if (limits.depth)
        full_budget = fmin(full_budget, limits.depth);

    int depth = 0;
    for (double budget = 0; budget < full_budget;) {
        budget = fmin(budget + BUDGET_STEP, full_budget);
        depth++;
        search_root(roots, count, budget);
        can_stop = true;
        best_line = roots[0].line;
        print_root_moves(roots, count, depth);
        if (out_of_patience(depth))
            break;
    }

    int chosen = choose_move(roots, count);
    int alternative = chosen == 0 ? 1 : 0;

    if (options.explain)
        explain(roots, count, chosen, options.limit_strength);
    forget_plan();
    remember_line(&plan[0], &roots[chosen].line);
    if (alternative < count)
        remember_line(&plan[1], &roots[alternative].line);
    if (!stopped)
        pause_until(start_time + pause);
    return roots[chosen].line.moves[0];
}

void think(const Limits *requested) {
    char text[6];
    Move move = decide(requested);

    if (same_move(move, NO_MOVE))
        printf("bestmove 0000\n");
    else
        printf("bestmove %s\n", move_to_string(&game.position, move, options.chess960, text));
}
