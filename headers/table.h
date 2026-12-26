#ifndef TABLE_H
#define TABLE_H

#include "defs.h"

#define DEFAULT_HASH 16
#define MAX_HASH 1024
#define CACHED_MOVES 64

enum { NO_BOUND, LOWER_BOUND, UPPER_BOUND, EXACT_BOUND };

typedef struct {
    uint64_t key;
    Move move;
    float budget;
    int16_t score;
    uint8_t bound;
    uint8_t age;
} Entry;

typedef struct {
    Move move;
    float cost;
    bool forcing;
} CachedMove;

typedef struct {
    uint64_t key;
    int worst_threat;
    int count;
    CachedMove moves[CACHED_MOVES];
} Policy;

void table_resize(int megabytes);
void table_clear(void);
void table_prepare(void);
uint64_t table_key(const Position *position);
uint64_t policy_key(const Position *position);
const Entry *table_probe(uint64_t key);
void table_store(uint64_t key, Move move, double budget, int score, int bound);
const Policy *policy_probe(uint64_t key);
Policy *policy_slot(uint64_t key);

#endif
