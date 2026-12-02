#pragma once

#include <cstddef>   // size_t, NULL
#include <cstdint>   // uint64_t
#include <vector>

/* Min heap item. val is the expiry time in ms. ref points to the index field of the owner
    (Entry::heap_idx) so owner always knows where its item is in the heap array*/
struct HeapItem {
    uint64_t val = 0;
    size_t *ref = NULL;
};

void heap_update(HeapItem *a, size_t pos, size_t len);
// Update item at pos if pos is inside the heap. Else add t as a new item
void heap_upsert(std::vector<HeapItem> &a, size_t pos, HeapItem t);
void heap_delete(std::vector<HeapItem> &a, size_t pos);
