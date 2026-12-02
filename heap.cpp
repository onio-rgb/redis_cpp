#include <bits/stdc++.h>
#include "heap.h"
using namespace std;

static inline size_t heap_parent(size_t i) {
    return (i+1)/2-1;
}

static inline size_t heap_left(size_t i) {
    return 2*i+1;
}

static inline size_t heap_right(size_t i) {
    return 2*i+2;
}

void heap_up(HeapItem *a, size_t pos) {
    HeapItem t = a[pos];
    while(pos > 0 && t.val < a[heap_parent(pos)].val)
    {
        a[pos] = a[heap_parent(pos)];
        *a[pos].ref = pos;
        pos = heap_parent(pos);
    }
    a[pos] = t;
    *a[pos].ref = pos;
}

void heap_down(HeapItem *a, size_t pos, size_t len) {
    while(true)
    {
        size_t l = heap_left(pos);
        size_t r = heap_right(pos);
        size_t tpos = pos;
        if(l < len && a[tpos].val > a[l].val)
        {
            tpos = l;
        }
        if(r < len && a[tpos].val > a[r].val)
        {
            tpos = r;
        }
        if(tpos != pos)
        {
            swap(a[tpos], a[pos]);
            *a[pos].ref = pos;
            *a[tpos].ref = tpos;
            pos = tpos;     // Keep sinking from the child's old slot
        }
        else
        {
            break;
        }
    }
}

void heap_update(HeapItem *a, size_t pos, size_t len) {
    if (pos > 0 && a[heap_parent(pos)].val > a[pos].val) {
        heap_up(a, pos);
    } else {
        heap_down(a, pos, len);
    }
}

void heap_upsert(vector<HeapItem> &a, size_t pos, HeapItem t) {
    if (pos < a.size()) {
        a[pos] = t;         // Already in the heap: replace it in place
    } else {
        pos = a.size();     // New item (pos is -1): it goes at the end
        a.push_back(t);
    }
    // Tell the owner where the item is now. If heap_update moves it, that rewrites this again
    *a[pos].ref = pos;
    heap_update(a.data(), pos, a.size());
}

void heap_delete(vector<HeapItem> &a, size_t pos) {
    a[pos] = a.back();
    *a[pos].ref = pos;
    a.pop_back();
    if (pos < a.size()) {
        heap_update(a.data(), pos, a.size());
    }
}
