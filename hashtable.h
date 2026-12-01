#pragma once

#include <cstddef>   // size_t, NULL
#include <cstdint>   // uint64_t

// get a pointer to the enclosing struct from a pointer to one of its members
#define container_of(ptr, T, member) \
    ((T *)((char *)(ptr) - offsetof(T, member)))

// hashtable node, should be embedded into the payload
struct HNode {
    HNode *next = NULL;
    uint64_t hcode = 0; // hash value
};

// a simple fixed-sized hashtable
struct HTab {
    HNode **tab = NULL; // array of slots
    size_t mask = 0;    // power of 2 array size, 2^n - 1
    size_t size = 0;    // number of keys
};

// the real hashtable interface.
// it uses 2 hashtables for progressive rehashing.
struct HMap {
    HTab newer;
    HTab older;
    size_t migrate_pos = 0;
};

HNode *hm_lookup(HMap *hmap, HNode *key, bool (*eq)(HNode *, HNode *));
void   hm_insert(HMap *hmap, HNode *node);
HNode *hm_delete(HMap *hmap, HNode *key, bool (*eq)(HNode *, HNode *));
void hm_for_each(HMap *hmap, bool (*cb)(HNode* node, void* arg), void *arg);
size_t hm_size(HMap *hmap);
void hm_clear(HMap *hmap);

inline uint64_t str_hash(const uint8_t *data, size_t len) {
    uint64_t h = 0xcbf29ce484222325ULL;      // FNV offset basis
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 0x100000001b3ULL;               // FNV prime
    }
    return h;
}
