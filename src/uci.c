#define _DEFAULT_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "defs.h"
#include "table.h"

#define HARD_TIME_FACTOR 3

#define MAX_WAITING 16

static const char START_FEN[] = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

static const char *const VARIANTS[VARIANT_COUNT] = {"chess", "crazyhouse", "3check", "progressive"};

Game game;

static char waiting[MAX_WAITING][MAX_COMMAND];
static int waiting_count;
static double initial_time;

long current_time(void) {
    struct timeval now;
    gettimeofday(&now, NULL);
    return now.tv_sec * 1000L + now.tv_usec / 1000;
}

static bool wait_for_input(struct timeval *patience) {
    fd_set inputs;

    FD_ZERO(&inputs);
    FD_SET(STDIN_FILENO, &inputs);
    return select(STDIN_FILENO + 1, &inputs, NULL, NULL, patience) > 0;
}

static bool input_available(void) {
    struct timeval no_wait = {0, 0};
    return wait_for_input(&no_wait);
}

static bool read_letter(char *letter) {
    ssize_t count = read(STDIN_FILENO, letter, 1);

    while (count < 0 && (errno == EAGAIN || errno == EINTR)) {
        wait_for_input(NULL);
        count = read(STDIN_FILENO, letter, 1);
    }
    return count == 1;
}

static bool read_command(char *command) {
    int length = 0;
    char letter;

    while (read_letter(&letter)) {
        if (letter == '\n') {
            command[length] = '\0';
            return true;
        }
        if (letter != '\r' && length < MAX_COMMAND - 1)
            command[length++] = letter;
    }
    command[length] = '\0';
    return length > 0;
}

static bool next_command(char *command) {
    if (!waiting_count)
        return read_command(command);

    strcpy(command, waiting[0]);
    waiting_count--;
    memmove(waiting[0], waiting[1], waiting_count * sizeof waiting[0]);
    return true;
}

bool stop_requested(void) {
    static char command[MAX_COMMAND];

    if (!input_available())
        return false;
    if (!read_command(command) || !strcmp(command, "quit"))
        exit(0);
    if (!strcmp(command, "stop"))
        return true;

    if (!strcmp(command, "isready"))
        printf("readyok\n");
    else if (waiting_count < MAX_WAITING)
        strcpy(waiting[waiting_count++], command);
    return false;
}

static void print_identity(void) {
    printf("id name engin %s\n", ENGINE_VERSION);
    printf("id author Hamza Inan\n");
    printf("option name MultiPV type spin default 1 min 1 max %d\n", MAX_MULTIPV);
    printf("option name UCI_LimitStrength type check default true\n");
    printf("option name Hash type spin default %d min 1 max %d\n", DEFAULT_HASH, MAX_HASH);
    printf("option name UCI_Elo type spin default 1500 min %d max %d\n", MIN_ELO, MAX_ELO);
    printf("option name HumanTiming type check default true\n");
    printf("option name UCI_Chess960 type check default false\n");
    printf("option name Explain type check default false\n");
    printf("option name UCI_Variant type combo default %s", VARIANTS[STANDARD]);
    for (int i = 0; i < VARIANT_COUNT; i++)
        printf(" var %s", VARIANTS[i]);
    printf("\n");
    printf("option name Persona type combo default %s", PERSONAS[0].name);
    for (int i = 0; i < PERSONA_COUNT; i++)
        printf(" var %s", PERSONAS[i].name);
    printf("\nuciok\n");
}

static int clamp(int value, int low, int high) {
    return max(low, min(value, high));
}

static int find_variant(const char *name) {
    for (int i = 0; i < VARIANT_COUNT; i++)
        if (!strcasecmp(name, VARIANTS[i]))
            return i;
    return STANDARD;
}

static void set_option(const char *command) {
    const char *separator = strstr(command, " value ");
    const char *value = separator ? separator + strlen(" value ") : "";

    if (strstr(command, "name MultiPV"))
        options.multipv = clamp(atoi(value), 1, MAX_MULTIPV);
    else if (strstr(command, "name Hash"))
        table_resize(clamp(atoi(value), 1, MAX_HASH));
    else if (strstr(command, "name UCI_LimitStrength"))
        options.limit_strength = !strcasecmp(value, "true");
    else if (strstr(command, "name UCI_Elo"))
        options.elo = clamp(atoi(value), MIN_ELO, MAX_ELO);
    else if (strstr(command, "name HumanTiming"))
        options.human_timing = !strcasecmp(value, "true");
    else if (strstr(command, "name UCI_Chess960"))
        options.chess960 = !strcasecmp(value, "true");
    else if (strstr(command, "name Explain"))
        options.explain = !strcasecmp(value, "true");
    else if (strstr(command, "name UCI_Variant"))
        options.variant = find_variant(value);
    else if (strstr(command, "name Persona"))
        options.persona = find_persona(value);

    update_level();
    table_clear();
}

static void start_game(const char *fen) {
    set_position(&game.position, fen, options.variant);
    game.length = 0;
    game.keys[0] = game.position.key;
}

static void start_new_match(void) {
    initial_time = 0;
    forget_plan();
    table_clear();
}

static bool find_move(const char *text, bool chess960, Move *found) {
    MoveList list;
    char candidate[6];

    generate_legal_moves(&game.position, &list);
    for (int i = 0; i < list.count; i++) {
        *found = list.items[i].move;
        if (!strcmp(text, move_to_string(&game.position, *found, chess960, candidate)))
            return true;
    }
    return false;
}

static bool play_text_move(const char *text) {
    Move move;

    if (!find_move(text, options.chess960, &move) && !find_move(text, !options.chess960, &move))
        return false;

    game.position = play_move(&game.position, move);
    game.length++;
    game.keys[game.length] = game.position.key;
    return true;
}

static void set_game(char *command) {
    const char *fen = strstr(command, "fen ");
    char *moves = strstr(command, " moves ");

    start_game(fen ? fen + strlen("fen ") : START_FEN);
    if (!moves)
        return;

    char *text = strtok(moves + strlen(" moves "), " ");
    while (text && game.length < MAX_GAME_LENGTH - 1 && play_text_move(text))
        text = strtok(NULL, " ");
}

static int number_after(const char *command, const char *name) {
    const char *found = strstr(command, name);
    return found ? atoi(found + strlen(name)) : 0;
}

static long time_for_move(const char *command) {
    bool white = game.position.side == WHITE;
    int move_time = number_after(command, " movetime ");
    int remaining = number_after(command, white ? " wtime " : " btime ");
    int increment = number_after(command, white ? " winc " : " binc ");
    int moves_to_go = number_after(command, " movestogo ");

    if (strstr(command, " infinite"))
        return 0;
    if (move_time)
        return max(1, move_time);
    if (!remaining)
        return 0;

    int share = remaining / (moves_to_go ? moves_to_go + 1 : 30) + increment * 3 / 4;
    return max(1, min(share, remaining / 2));
}

static void limit_time(const char *command, Limits *limits) {
    bool white = game.position.side == WHITE;
    int remaining = number_after(command, white ? " wtime " : " btime ");
    long share = time_for_move(command);

    limits->time = share;
    limits->soft_time = share / 2;
    bool fixed = !share || number_after(command, " movetime ");
    if (fixed || options.limit_strength || game.position.variant == PROGRESSIVE)
        return;
    limits->soft_time = share * 3 / 4;
    limits->time = max(1, min(share * HARD_TIME_FACTOR, remaining / 4));
}

static Clock read_clock(const char *command) {
    bool white = game.position.side == WHITE;
    Clock clock = {
        .remaining = number_after(command, white ? " wtime " : " btime ") / 1000.0,
        .increment = number_after(command, white ? " winc " : " binc ") / 1000.0,
    };

    if (clock.remaining > initial_time)
        initial_time = clock.remaining;
    clock.initial = initial_time;
    return clock;
}

static void start_thinking(const char *command) {
    Limits limits = {
        .infinite = strstr(command, " infinite") != NULL,
        .clock = read_clock(command),
        .depth = number_after(command, " depth "),
        .nodes = number_after(command, " nodes "),
    };
    limit_time(command, &limits);
    think(&limits);
}

void uci_loop(void) {
    static char command[MAX_COMMAND];

    update_level();
    start_game(START_FEN);

    while (next_command(command)) {
        if (!strcmp(command, "uci"))
            print_identity();
        else if (!strcmp(command, "isready"))
            printf("readyok\n");
        else if (!strcmp(command, "ucinewgame"))
            start_new_match();
        else if (!strncmp(command, "setoption ", 10))
            set_option(command);
        else if (!strncmp(command, "position ", 9))
            set_game(command);
        else if (!strncmp(command, "go", 2))
            start_thinking(command);
        else if (!strcmp(command, "quit"))
            break;
    }
}
