#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include "zset.h"
#include <bits/stdc++.h>
using namespace std;

// Avoids malloc in ZNode init for every lookup/comparision for a node.
struct HKey {
    HNode node;
    const char *name = NULL;
    size_t len = 0;
};

static bool hcmp(HNode *node, HNode *key) {
    ZNode *znode = container_of(node, ZNode, hnode);
    HKey *hkey = container_of(key, HKey, node);
    if (znode->len != hkey->len) {
        return false;
    }
    return 0 == memcmp(znode->name, hkey->name, znode->len);
}

static ZNode *znode_new(const char *name, size_t len, double score) {
    ZNode *znode = (ZNode *)malloc(sizeof(ZNode) + len);
    memcpy(znode->name, name, len);
    znode->len = len;
    znode->score = score;
    znode->hnode.hcode = str_hash((const uint8_t *)name, len);
    znode->hnode.next = NULL;
    avl_init(&znode->avlnode);
    return znode;
}

static void znode_del(ZNode *node) {
    free(node);
}

static bool zless(AVLNode *lhs, double score, const char *name, size_t len) {
    ZNode *lhs_zn = container_of(lhs, ZNode, avlnode);
    if(lhs_zn->score != score)
    {
        return lhs_zn->score < score;
    }
    int rv = memcmp(lhs_zn->name, name, min(lhs_zn->len, len));
    return rv != 0 ? rv < 0 : (lhs_zn->len < len);
}

static bool zless(AVLNode *lhs, AVLNode *rhs) {
    ZNode *lhs_zn = container_of(lhs, ZNode, avlnode);
    ZNode *rhs_zn = container_of(rhs, ZNode, avlnode);
    if(lhs_zn->score != rhs_zn->score)
    {
        return lhs_zn->score < rhs_zn->score;
    }
    int rv = memcmp(lhs_zn->name, rhs_zn->name, min(lhs_zn->len, rhs_zn->len));
    return rv != 0 ? rv < 0 : (lhs_zn->len < rhs_zn->len);
}

static void tree_insert(ZSet *zset, ZNode *node) {
    search_and_insert(&zset->root, &node->avlnode, zless);
}

static void zset_update(ZSet *zset, ZNode *node, double score) {
    zset->root = avl_del(&node->avlnode);
    avl_init(&node->avlnode);
    node->score = score;
    tree_insert(zset, node);
}

ZNode *zset_lookup(ZSet *zset, const char *name, size_t len) {
    if (!zset->root) {
        return NULL;
    }
    HKey key;
    key.node.hcode = str_hash((uint8_t *)name, len);
    key.name = name;
    key.len = len;
    HNode *found = hm_lookup(&zset->hmap, &key.node, &hcmp);
    return found ? container_of(found, ZNode, hnode) : NULL;
}

bool zset_insert(ZSet *zset, const char *name, size_t len, double score) {
    if(ZNode *node = zset_lookup(zset, name, len))
    {
        zset_update(zset, node, score);
        return false;
    }
    ZNode *znew = znode_new(name, len, score);
    hm_insert(&zset->hmap, &znew->hnode);
    tree_insert(zset, znew);
    return true;
}

void zset_delete(ZSet *zset, ZNode *node) {
    HKey key;
    key.len = node->len;
    key.name = node->name;
    key.node = node->hnode;
    zset->root = avl_del(&node->avlnode);
    hm_delete(&zset->hmap, &key.node, hcmp);
    znode_del(node);
}

// free every ZNode in the subtree, children before the parent.
// recursion depth is the tree height, which AVL keeps at O(log n).
static void tree_dispose(AVLNode *node) {
    if(!node)
    {
        return;
    }
    tree_dispose(node->left);
    tree_dispose(node->right);
    znode_del(container_of(node, ZNode, avlnode));
}

// free all members and leave the zset empty and reusable.
// every ZNode is in both the hashtable and the tree, so the nodes are freed
// once (through the tree); hm_clear only releases the hashtable's slot arrays.
void zset_clear(ZSet *zset) {
    hm_clear(&zset->hmap);
    tree_dispose(zset->root);
    zset->root = NULL;
}

// find the first node >= (score, name) in sort order, or NULL if every node is
// smaller. walks from the root down to a leaf; an empty tree returns NULL.
ZNode *zset_seekge(ZSet *zset, double score, const char *name, size_t len) {
    AVLNode *node = zset->root;
    AVLNode *found = NULL;
    while(node)
    {
        if(zless(node, score, name, len))
        {
            node = node->right;     // node < target: the answer is to the right
        }
        else
        {
            found = node;           // node >= target: a candidate, try for a smaller one on the left
            node = node->left;
        }
    }
    return found ? container_of(found, ZNode, avlnode) : NULL;
}

// a NULL start (e.g. zset_seekge found nothing) has no neighbours: NULL
ZNode *znode_offset(ZNode *node, int64_t offset) {
    AVLNode *off_node = node ? avl_offset(&node->avlnode, offset) : NULL;
    return off_node ? container_of(off_node, ZNode, avlnode) : NULL;
}
