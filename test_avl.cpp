// standalone test for avl.cpp
// build: g++ -Wall -Werror -g -Og avl.cpp test_avl.cpp -o test_avl
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <set>
#include "avl.h"
#include "hashtable.h"  // container_of

// payload type: the AVLNode is embedded, the key lives next to it
struct Data {
    AVLNode node;
    uint32_t val = 0;
};

// owns the node
struct Container {
    AVLNode *root = NULL;
};

// insert `val` (duplicates allowed); c.root points at the root afterwards
static void add(Container &c, uint32_t val) {
    // TODO
}

// remove and free one node holding `val`; false if there is none
static bool del(Container &c, uint32_t val) {
    // TODO
    return false;
}

// assert every invariant of the subtree at `node`, whose parent should be
// `parent`: parent links, cached heights, AVL balance, BST ordering
static void avl_verify(AVLNode *parent, AVLNode *node) {
    // TODO
}

// collect the subtree's values, in order
static void extract(AVLNode *node, std::multiset<uint32_t> &extracted) {
    // TODO
}

// the node is valid and holds exactly the values in `ref`
static void container_verify(Container &c, const std::multiset<uint32_t> &ref) {
    // TODO
}

// free every node
static void dispose(Container &c) {
    // TODO
}

int main() {
    // TODO: test cases, for example
    //  - an empty node verifies
    //  - insert / delete a single value
    //  - sequential inserts (the worst case for an unbalanced BST)
    //  - random inserts and deletes, checked against a std::multiset
    //  - insert at every position into trees of size 0..N
    //  - delete every position from trees of size 0..N
    fprintf(stderr, "no tests yet\n");
    return 1;
}
