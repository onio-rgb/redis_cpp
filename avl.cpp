#include <assert.h>
#include <bits/stdc++.h>
#include "avl.h"
using namespace std;

static void avl_update(AVLNode *node) {
    node->height = 1 + max(avl_height(node->left), avl_height(node->right));
    node->cnt = 1 + avl_cnt(node->left) + avl_cnt(node->right);
}

static AVLNode *rot_left(AVLNode *node) {
    AVLNode *parent = node->parent;
    AVLNode *new_node = node->right;
    AVLNode *rl = new_node->left;
    new_node->left = node;
    node->right = rl;

    if(rl)
    {
        rl->parent = node;
    }
    node->parent = new_node;
    new_node->parent = parent;
    avl_update(node);
    avl_update(new_node);
    return new_node;
}

static AVLNode *rot_right(AVLNode *node) {
    AVLNode *parent = node->parent;
    AVLNode *new_node = node->left;
    AVLNode *lr = new_node->right;
    new_node->right = node;
    node->left = lr;

    if(lr)
    {
        lr->parent = node;
    }
    node->parent = new_node;
    new_node->parent = parent;
    avl_update(node);
    avl_update(new_node);
    return new_node;
}

static AVLNode *avl_fix_left(AVLNode *node) {
    if(avl_height(node->left->left) < avl_height(node->left->right))
    {
        node->left = rot_left(node->left);
    }
    return rot_right(node);
}

static AVLNode *avl_fix_right(AVLNode *node) {
    if(avl_height(node->right->right) < avl_height(node->right->left))
    {
        node->right = rot_right(node->right);
    }
    return rot_left(node);
}

AVLNode *avl_fix(AVLNode *node) {
    while(true)
    {
        AVLNode *parent = node->parent;
        AVLNode **from = &node;
        if(parent)
        {
            from = parent->left == node ? &parent->left : &parent->right;
        }
        avl_update(node);
        uint32_t l = avl_height(node->left);
        uint32_t r = avl_height(node->right);
        if (l == r + 2) {
            *from = avl_fix_left(node);
        } else if (l + 2 == r) {
            *from = avl_fix_right(node);
        }
        if (!parent) {
            return *from;
        }
        node = parent;
    }
}

static AVLNode *avl_del_easy(AVLNode *node) {
    AVLNode *new_node = node->left ? node->left : (node->right ? node->right : nullptr);
    AVLNode *parent = node->parent;
    AVLNode **from = nullptr;
    if(parent)
    {
        from = parent->left == node ? &parent->left : &parent->right;
    }
    if(new_node)
    {
        new_node->parent = parent;
    }
    if(!parent)
    {
        return new_node;
    }
    *from = new_node;
    return avl_fix(parent);
}

AVLNode *avl_del(AVLNode *node) {
    if (!node->left || !node->right) {
        return avl_del_easy(node);
    }
    AVLNode *victim = node->right;
    while (victim->left) {
        victim = victim->left;
    }
    AVLNode *root = avl_del_easy(victim);
    *victim = *node;
    if (victim->left) {
        victim->left->parent = victim;
    }
    if (victim->right) {
        victim->right->parent = victim;
    }
    AVLNode **from = &root;
    AVLNode *parent = node->parent;
    if (parent) {
        from = parent->left == node ? &parent->left : &parent->right;
    }
    *from = victim;
    return root;
}

AVLNode *avl_offset(AVLNode *node, int64_t offset) {
    int64_t pos = 0;
    while(pos != offset)
    {
        if(pos < offset && pos + avl_cnt(node->right) >= offset)
        {
            node = node->right;
            pos += avl_cnt(node->left) + 1;
        }
        else if(pos > offset && pos - avl_cnt(node->left) <= offset)
        {
            node = node->left;
            pos -= avl_cnt(node->right) + 1;
        }
        else
        {
            AVLNode *parent = node->parent;
            if(!parent)
            {
                return NULL;
            }
            if(parent->right == node)
            {
                pos -= avl_cnt(node->left) + 1;
            }
            else
            {
                pos += avl_cnt(node->right) + 1;
            }
            node = parent;
        }
    }
    return node;
}


void search_and_insert(AVLNode **root, AVLNode *new_node, bool (*less)(AVLNode *, AVLNode *))
{
    AVLNode *parent = NULL;
    AVLNode **from = root;
    for (AVLNode *node = *root; node; ) {
        from = less(new_node, node) ? &node->left : &node->right;
        parent = node;
        node = *from;
    }
    *from = new_node;
    new_node->parent = parent;
    *root = avl_fix(new_node);
}

AVLNode* search_and_delete(AVLNode **root, int32_t (*cmp)(AVLNode *, void *), void *key)
{
    for (AVLNode *node = *root; node; ) {
        int32_t r = cmp(node, key);
        if (r < 0) {
            node = node->right;
        } else if (r > 0) {
            node = node->left;
        } else { 
            *root = avl_del(node);
            return node;
        }
    }
    return NULL;
}