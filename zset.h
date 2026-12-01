#pragma once

#include "avl.h"
#include "hashtable.h"

struct ZSet {
    AVLNode *root = NULL;
    HMap hmap;
};

struct ZNode {
    AVLNode avlnode;
    HNode hnode;
    double score;
    size_t len;
    char name[0];
};

bool   zset_insert(ZSet *zset, const char *name, size_t len, double score);
ZNode *zset_lookup(ZSet *zset, const char *name, size_t len);
void   zset_delete(ZSet *zset, ZNode *node);
ZNode *zset_seekge(ZSet *zset, double score, const char *name, size_t len);
ZNode *znode_offset(ZNode *node, int64_t offset);
void   zset_clear(ZSet *zset);
