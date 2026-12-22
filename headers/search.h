#ifndef SEARCH_H
#define SEARCH_H

#include "defs.h"

typedef struct {
    Move moves[MAX_PLY];
    int length;
} Line;

typedef struct {
    double appeal;
    double cost;
    int score;
    Line line;
} RootMove;

extern int engine_side;
extern bool stopped;

void count_node(void);
bool is_checkmate(const Position *position);
double style_appeal(const int *before, const Position *after, Move move);

void start_series(int limit, int margin);
int search_series(RootMove *roots, int width);
void remember_series(const Line *line);
bool recall_series(Move *move);
void measure_series(const Position *position, int side, int *aspects);

#endif
