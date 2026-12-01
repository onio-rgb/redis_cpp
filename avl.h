#pragma once

#include <cstddef>   // NULL
#include <cstdint>   // uint32_t

// intrusive AVL node node, should be embedded into the payload
struct AVLNode {
    AVLNode *parent = NULL;
    AVLNode *left = NULL;
    AVLNode *right = NULL;
    uint32_t height = 0;    // auxiliary data: height of the subtree rooted here
    uint32_t cnt = 0;
};

// reset a node before inserting it: no links, height of a single node
inline void avl_init(AVLNode *node) {
    node->cnt = 1;
    node->parent = NULL;
    node->left = NULL;
    node->right = NULL;
    node->height = 1;
}

// height of a subtree
inline uint32_t avl_height(AVLNode *node) {
    return node ? node->height : 0;
}

inline uint32_t avl_cnt(AVLNode *node) {
    // TODO
    return node ? node->cnt : 0;
}

// call after attaching a new leaf, or after any other change below `node`.
// restores cached heights and AVL balance from `node` up to the root.
// returns the (possibly new) root of the whole node.
AVLNode *avl_fix(AVLNode *node);

// unlink `node` from its node (does not free it).
// returns the (possibly new) root of the whole node, NULL if it is now empty.
AVLNode *avl_del(AVLNode *node);

AVLNode *avl_offset(AVLNode *node, int64_t offset);

void search_and_insert(AVLNode **root, AVLNode *new_node, bool (*less)(AVLNode *, AVLNode *));
AVLNode* search_and_delete(AVLNode **root, int32_t (*cmp)(AVLNode *, void *), void *key);
