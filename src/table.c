#include <stdlib.h>
#include <string.h>

#include "table.h"

#define CLUSTER 4
#define AGE_PENALTY 8
#define MIX_PROMOTED 0xbf58476d1ce4e5b9ULL
#define MIX_LAST 0x94d049bb133111ebULL
#define MIX_PREVIOUS 0xd6e8feb86659fd93ULL
#define MIX_CAPTURED 0xa0761d6478bd642fULL

static Entry *entries;
static Policy *policies;
static size_t entry_clusters;
static size_t policy_count;
static int hash_size = DEFAULT_HASH;
static uint8_t current_age;

static void release(void) {
    free(entries);
    free(policies);
    entries = NULL;
    policies = NULL;
    entry_clusters = 0;
    policy_count = 0;
}

static bool allocate(int megabytes) {
    size_t half = (size_t)megabytes << 19;

    entry_clusters = half / (CLUSTER * sizeof(Entry));
    policy_count = half / sizeof(Policy);
    entries = calloc(entry_clusters * CLUSTER, sizeof(Entry));
    policies = calloc(policy_count, sizeof(Policy));
    return entries && policies;
}

void table_resize(int megabytes) {
    hash_size = megabytes;
    release();
}

void table_clear(void) {
    if (!entries)
        return;
    memset(entries, 0, entry_clusters * CLUSTER * sizeof(Entry));
    memset(policies, 0, policy_count * sizeof(Policy));
}

void table_prepare(void) {
    current_age++;
    for (int size = hash_size; !entries && size; size /= 2)
        if (!allocate(size))
            release();
}

uint64_t table_key(const Position *position) {
    return position->key ^ (position->promoted * MIX_PROMOTED);
}

static uint64_t move_bits(Move move) {
    return move.from | move.to << 8 | move.promotion << 16 | (uint64_t)move.kind << 24;
}

uint64_t policy_key(const Position *position) {
    return table_key(position)
         ^ ((move_bits(position->last_move) + 1) * MIX_LAST)
         ^ ((move_bits(position->previous_move) + 1) * MIX_PREVIOUS)
         ^ (position->last_captured * MIX_CAPTURED);
}

static Entry *cluster_of(uint64_t key) {
    return &entries[(key % entry_clusters) * CLUSTER];
}

const Entry *table_probe(uint64_t key) {
    if (!entries)
        return NULL;

    const Entry *cluster = cluster_of(key);
    for (int i = 0; i < CLUSTER; i++)
        if (cluster[i].key == key && cluster[i].bound != NO_BOUND)
            return &cluster[i];
    return NULL;
}

static double worth_keeping(const Entry *entry) {
    return entry->budget - AGE_PENALTY * (uint8_t)(current_age - entry->age);
}

void table_store(uint64_t key, Move move, double budget, int score, int bound) {
    if (!entries)
        return;

    Entry *cluster = cluster_of(key);
    Entry *slot = cluster;
    for (int i = 0; i < CLUSTER; i++) {
        if (cluster[i].key == key || cluster[i].bound == NO_BOUND) {
            slot = &cluster[i];
            break;
        }
        if (worth_keeping(&cluster[i]) < worth_keeping(slot))
            slot = &cluster[i];
    }
    if (slot->key == key && !is_played(move))
        move = slot->move;
    *slot = (Entry){key, move, (float)budget, (int16_t)score, (uint8_t)bound, current_age};
}

const Policy *policy_probe(uint64_t key) {
    if (!policies)
        return NULL;

    const Policy *policy = &policies[key % policy_count];
    return policy->key == key && policy->count ? policy : NULL;
}

Policy *policy_slot(uint64_t key) {
    return policies ? &policies[key % policy_count] : NULL;
}
