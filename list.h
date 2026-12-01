#pragma once

#include <cstddef>   // For NULL

/* Intrusive doubly linked list. Node is embedded in the struct that goes in the list,
    get the struct back using container_of. List is circular with a dummy head node.
    Empty list is just head pointing to itself so no NULL checks for first/last node*/
struct DList {
    DList *prev = NULL;
    DList *next = NULL;
};

inline void dlist_init(DList *node) {
    node->prev = node->next = node;
}

inline bool dlist_empty(DList *node) {
    return node->next == node;
}

// Unlink node from its list. Neighbours point to each other now
inline void dlist_detach(DList *node) {
    DList *prev = node->prev;
    DList *next = node->next;
    prev->next = next;
    next->prev = prev;
}

// Put rookie just before target. Passing head as target adds it at the end of list
inline void dlist_insert_before(DList *target, DList *rookie) {
    DList *prev = target->prev;
    prev->next = rookie;
    rookie->prev = prev;
    rookie->next = target;
    target->prev = rookie;
}
