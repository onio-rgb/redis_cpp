#include <bits/stdc++.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/ip.h>
#include <assert.h>
#include <time.h>
#include "hashtable.h"
#include "zset.h"
#include "list.h"
#include "heap.h"
using namespace std;

#define MAX_CONN 16
#define max_size_msg 32 << 20

enum {
    TAG_NIL = 0,    // nil
    TAG_ERR = 1,    // error code + msg
    TAG_STR = 2,    // string
    TAG_INT = 3,    // int64
    TAG_DBL = 4,    // double
    TAG_ARR = 5,    // array
    TAG_OK = 6,     // success, no payload
};

enum {
    RES_OK = 0,
    RES_ERR = 1,
    RES_NX = 2,
    RES_TOO_BIG = 3,
    RES_BAD_TYP = 4,
    RES_BAD_ARG = 5,
};

enum {
    T_INIT = 0,
    T_STR = 1,
    T_ZSET = 2,
};

static struct {
    HMap db;
} kv;

struct Entry
{
    HNode node;
    string key;
    const uint32_t type = T_INIT;
    // Used for TTL related heap actions.
    size_t heap_idx = -1;
    union {
        string val;
        ZSet zset;
    };

    explicit Entry(uint32_t t = T_INIT) : type(t)
    {
        if(type == T_STR)
        {
            new (&val) string();
        }
        else if(type == T_ZSET)
        {
            new (&zset) ZSet();
        }
    }
    ~Entry()
    {
        if(type == T_STR)
        {
            val.~string();
        }
        else if(type == T_ZSET)
        {
            zset_clear(&zset);
            zset.~ZSet();
        }
    }
};
struct Buffer
{
    vector<uint8_t> arr;
    uint8_t* buff_begin;
    uint8_t* buff_end;
    uint8_t* data_begin;
    uint8_t* data_end;

    size_t size() const
    {
        return data_end - data_begin;
    }
    uint8_t* data() const
    {
        return data_begin;
    }
    uint8_t* end() const
    {
        return data_end;
    }
    uint8_t* begin() const
    {
        return data_begin;
    }

};
struct Response
{
    uint8_t status = RES_OK;
    vector<uint8_t> data;
};
static void die(const char* msg)
{
    fprintf(stderr, "[%d], [%s]\n", errno, msg);
    abort(); /* Sends SIGABRT signal*/
}
static void msg_errno(const char *msg) {
    fprintf(stderr, "[errno:%d] %s\n", errno, msg);
}
struct Conn
{
    int fd = -1;
    bool want_read = false;
    bool want_write = false;
    bool want_close = false;
    Buffer outgoing;
    Buffer incoming;
    // For idle timeout
    uint64_t last_active_ms = 0;
    DList idle_node;
};

// Conn for every client. Index is the fd
static vector<struct Conn*> fd2Conn;

// Heap to store TTL for each entry
vector<HeapItem> heap;

/* All conns sorted by last activity. Timeout is same for every conn so the conn with the latest
    activity always has the farthest deadline. On accept and on every poll event the conn is detached
    from its old position and pushed to the back (insert before head). List stays sorted without any comparison.
    Front (idle_list.next) is the least recently active conn and expires first, back (idle_list.prev) is the most recent.
    So only the front needs to be checked for poll timeout and for closing idle conns*/
static DList idle_list;

const uint64_t k_idle_timeout_ms = 5 * 1000;

// Monotonic clock since wall clock can jump (NTP, manual change) and mess up the timeouts
static uint64_t get_monotonic_msec()
{
    struct timespec tv = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &tv);
    return uint64_t(tv.tv_sec) * 1000 + tv.tv_nsec / 1000 / 1000;
}

static bool entry_eq(HNode *lhs, HNode *rhs) {
    struct Entry *le = container_of(lhs, struct Entry, node);
    struct Entry *re = container_of(rhs, struct Entry, node);
    return le->key == re->key;
}

static Entry *entry_new(uint32_t type) {
    // TODO
    return NULL;
}

static void entry_set_ttl(Entry *ent, int64_t ttl_ms);    // Defined below with the TTL code

/* Free an Entry that is already out of kv.db. Takes it off the TTL heap first, else the heap
    keeps a ref into freed memory. The destructor frees val or the zset*/
static void entry_del(Entry *ent) {
    entry_set_ttl(ent, -1);
    delete ent;
}

static void fd_set_nb(int fd) {
    errno = 0;
    int flags = fcntl(fd, F_GETFL, 0);
    if (errno) {
        die("fcntl error");
        return;
    }

    flags |= O_NONBLOCK;

    errno = 0;
    (void)fcntl(fd, F_SETFL, flags);
    if (errno) {
        die("fcntl error");
    }
}
static Conn *handle_accept(int fd) {
    struct sockaddr_in client_addr = {};
    socklen_t addrlen = sizeof(client_addr);
    int connfd = accept(fd, (struct sockaddr *)&client_addr, &addrlen);
    if (connfd < 0) {
        msg_errno("accept() error");
        return NULL;
    }
    uint32_t ip = client_addr.sin_addr.s_addr; // Big endian. Print in reverse
    fprintf(stderr, "new client from %u.%u.%u.%u:%u\n",
        ip & 255, (ip >> 8) & 255, (ip >> 16) & 255, ip >> 24,
        ntohs(client_addr.sin_port)
    );

    fd_set_nb(connfd);

    Conn *conn = new Conn();
    conn->fd = connfd;
    conn->want_read = true;
    // Start idle timer for the new conn
    conn->last_active_ms = get_monotonic_msec();
    dlist_insert_before(&idle_list, &conn->idle_node);
    return conn;
}

static void buff_truncate(Buffer &buf, size_t n)
{
    assert(n <= buf.size());
    buf.data_end = buf.data_begin + n;
}

static void buff_append(Buffer &buf, const uint8_t *data, size_t len) {
    size_t data_len = buf.size();
    size_t head_len = buf.data_begin - buf.buff_begin;
    size_t tail_len = buf.buff_end - buf.data_end;
    // Tail len insufficient
    if(len > tail_len)
    {
        // But can accomodate by moving exisitng data to head
        if(head_len + tail_len >= len)
        {
            if (data_len > 0) {
                memmove(buf.buff_begin, buf.data_begin, data_len);
            }
            buf.data_begin = buf.buff_begin;
            buf.data_end = buf.buff_begin + data_len;
        }
        // Need to reallocate if even head + tail space cant accomodate.
        else
        {
            size_t current_cap = buf.buff_end - buf.buff_begin;
            size_t new_cap = max(2*current_cap, current_cap + len + 512);

            vector<uint8_t> new_arr(new_cap, 0);
            memcpy(new_arr.data(), buf.data_begin, data_len);

            buf.data_begin = new_arr.data();
            buf.data_end = new_arr.data() + data_len;
            buf.buff_begin = new_arr.data();
            buf.buff_end = new_arr.data() + new_cap;

            // O(1) instead of direct assign which is O(N) does deep copy.
            buf.arr = move(new_arr);
        }
    }
    memcpy(buf.data_end, data, len);
    buf.data_end += len;
}

static void buff_append_u8(Buffer &buf, const uint8_t data) {
    buff_append(buf, &data, sizeof(data));
}

static void buff_append_u32(Buffer &buf, const uint32_t data) {
    buff_append(buf, (const uint8_t*)&data, sizeof(data)); 
}

static void buff_append_i64(Buffer &buf, const int64_t data) {
    buff_append(buf, (const uint8_t*)&data, sizeof(data));
}

static void buf_consume(Buffer &buf, size_t n)
{
    assert(n <= buf.size());
    buf.data_begin += n;
    if (buf.data_begin == buf.data_end) {
        buf.data_begin = buf.buff_begin;
        buf.data_end = buf.buff_begin;
    }
}
static bool read_u32(uint8_t **msg, const uint8_t *end, uint32_t &out)
{
    if(*msg + 4 > end)
    {
        fprintf(stderr, "read_u32 fail");
        return false;
    }
    memcpy(&out, *msg, 4);
    *msg += 4;
    return true;
}
static bool read_string(uint8_t **msg, const uint8_t *end, const size_t len, string &out)
{
    if(*msg + len > end)
    {
        fprintf(stderr, "read_string fail");
        return false;
    }
    out.assign(*msg, *msg + len);
    *msg += len;
    return true;
}

/* Parse the input request of format nstr|len1|req1|len2|req2.....|lennstr|reqnstr|
    and return the list of commands in vector<string> out*/
static int parse_req(uint8_t *req, size_t size, vector<string> &out)
{
    const uint8_t* end = req + size;
    uint32_t nstr = 0;
    if(!read_u32(&req, end, nstr))
    {
        fprintf(stderr, "Not able to read nstr");
        return -1;
    }
    if(nstr > max_size_msg)
    {
        return -1;
    }
    while(out.size() < (size_t)nstr)
    {
        uint32_t len = 0;
        if(!read_u32(&req, end, len))
        {
            return -1;
        }
        out.push_back(string());
        if(!read_string(&req, end, len, out.back()))
        {
            return -1;
        }
    }
    return 0;
}
static string err_msg;

static void out_err(Buffer &buff, uint8_t err_code)
{
    // TAG_ERR | code(u8) | len(u32) | msg
    buff_append_u8(buff, TAG_ERR);
    buff_append_u8(buff, err_code);
    buff_append_u32(buff, (uint32_t)err_msg.size());
    buff_append(buff, (const uint8_t *)err_msg.data(), err_msg.size());
}
static void out_str(Buffer &buff, const uint8_t *str, const size_t len)
{
    buff_append_u8(buff, TAG_STR);
    buff_append_u32(buff, (const uint32_t)len);
    buff_append(buff, str, len);
}
static void out_arr(Buffer &buff, const uint32_t len)
{
    buff_append_u8(buff, TAG_ARR);
    buff_append_u32(buff, len);
}
static void out_int(Buffer &buff, const int64_t val)
{
    buff_append_u8(buff, TAG_INT);
    buff_append_i64(buff, val);
}
static void out_ok(Buffer &buff)
{
    buff_append_u8(buff, TAG_OK);
}
static void out_nil(Buffer &buff)
{
    buff_append_u8(buff, TAG_NIL);
}
static void out_dbl(Buffer &buff, double val)
{
    buff_append_u8(buff, TAG_DBL);
    buff_append(buff, (const uint8_t *)&val, sizeof(val));
}
static size_t out_begin_arr(Buffer &buff)
{
    buff_append_u8(buff, TAG_ARR);
    size_t pos = buff.size();
    buff_append_u32(buff, 0);
    return pos;
}
static void out_end_arr(Buffer &buff, size_t pos, uint32_t n)
{
    assert(buff.data()[pos - 1] == TAG_ARR);
    memcpy(buff.data() + pos, &n, 4);
}

static void entry_set_ttl(Entry *ent, int64_t ttl_ms) {
    if (ttl_ms < 0 && ent->heap_idx != (size_t)-1) {
        // setting a negative TTL means removing the TTL
        heap_delete(heap, ent->heap_idx);
        ent->heap_idx = -1;
    } else if (ttl_ms >= 0) {
        // add or update the heap data structure
        uint64_t expire_at = get_monotonic_msec() + (uint64_t)ttl_ms;
        HeapItem item = {expire_at, &ent->heap_idx};
        heap_upsert(heap, ent->heap_idx, item);
    }
}

static void do_get(const string &key, Buffer &out)
{
    Entry query;    // lookup key only: stack is enough
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *res = hm_lookup(&kv.db, &query.node, entry_eq);
    if(res == NULL)
    {
        err_msg = "Not found";
        out_err(out, RES_NX);
        return;
    }
    Entry *ent = container_of(res, Entry, node);
    if(ent->type != T_STR)
    {
        // only a T_STR entry has `val` constructed in its union
        err_msg = "expect string";
        out_err(out, RES_BAD_TYP);
        return;
    }
    const string &val = ent->val;
    assert(val.size() <= max_size_msg);
    out_str(out, (const uint8_t *)val.data(), val.size());
}
static void do_set(const string &key, const string &val, Buffer &out)
{
    Entry query;
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *res = hm_lookup(&kv.db, &query.node, entry_eq);
    if(res == NULL)
    {
        Entry *ent = new Entry(T_STR);
        ent->key = key;
        ent->val = val;
        ent->node.hcode = query.node.hcode;
        hm_insert(&kv.db, &ent->node);
    }
    else
    {
        Entry *ent = container_of(res, Entry, node);
        if(ent->type != T_STR)
        {
            // writing `val` would overwrite the zset living in the same union
            err_msg = "expect string";
            out_err(out, RES_BAD_TYP);
            return;
        }
        ent->val = val;
    }
    out_ok(out);
}
static void do_del(const string &key, Buffer &out)
{
    Entry query;
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *res = hm_delete(&kv.db, &query.node, entry_eq);
    out_int(out, res ? 1 : 0);  // number of keys removed
    if (res) {
        entry_del(container_of(res, Entry, node));
    }
}
static bool fetch_keys(HNode* hnode, void *arg)
{
    string &key = container_of(hnode, Entry, node)->key;
    out_str(*(Buffer *)arg, (const uint8_t *)key.data(), key.size());
    return true;
} 
static void do_keys(Buffer &out)
{
    out_arr(out, hm_size(&kv.db));
    hm_for_each(&kv.db, fetch_keys, (void *)&out);
}
static bool str2dbl(const string &s, double &out)
{
    char *endp = NULL;
    out = strtod(s.c_str(), &endp);
    return !s.empty() && endp == s.c_str() + s.size() && !isnan(out);
}
static bool str2int(const string &s, int64_t &out)
{
    char *endp = NULL;
    errno = 0;
    out = strtoll(s.c_str(), &endp, 10);
    return !s.empty() && endp == s.c_str() + s.size() && errno == 0;
}
static ZSet k_empty_zset;

static ZSet *expect_zset(const string &key)
{
    Entry query;
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *found = hm_lookup(&kv.db, &query.node, entry_eq);
    if(!found)
    {
        return &k_empty_zset;
    }
    Entry *ent = container_of(found, Entry, node);
    return ent->type == T_ZSET ? &ent->zset : NULL;
}
static void do_zadd(vector<string> &cmd, Buffer &out)
{
    double score = 0;
    if(!str2dbl(cmd[2], score))
    {
        err_msg = "expect float";
        out_err(out, RES_BAD_ARG);
        return;
    }

    Entry query;
    query.key = cmd[1];
    query.node.hcode = str_hash((const uint8_t *)query.key.data(), query.key.size());
    HNode *found = hm_lookup(&kv.db, &query.node, entry_eq);

    Entry *ent = NULL;
    if(!found)
    {
        ent = new Entry(T_ZSET);
        ent->key = query.key;
        ent->node.hcode = query.node.hcode;
        hm_insert(&kv.db, &ent->node);
    }
    else
    {
        ent = container_of(found, Entry, node);
        if(ent->type != T_ZSET)
        {
            err_msg = "expect zset";
            out_err(out, RES_BAD_TYP);
            return;
        }
    }

    const string &name = cmd[3];
    bool added = zset_insert(&ent->zset, name.data(), name.size(), score);
    out_int(out, added ? 1 : 0);
}
static void do_zrem(vector<string> &cmd, Buffer &out)
{
    const string &name = cmd[2];
    ZSet *zset = expect_zset(cmd[1]);
    if(!zset)
    {
        err_msg = "expect zset";
        out_err(out, RES_BAD_TYP);
        return;
    }
    if(zset == &k_empty_zset)
    {
        // key not found: nothing to remove
        out_int(out, 0);
        return;
    }
    ZNode *znode = zset_lookup(zset, name.data(), name.size());
    if(!znode)
    {
        out_int(out, 0);
        return;
    }
    zset_delete(zset, znode);
    out_int(out, 1);
}
static void do_zscore(vector<string> &cmd, Buffer &out)
{
    const string &name = cmd[2];
    ZSet *zset = expect_zset(cmd[1]);
    if(!zset)
    {
        err_msg = "expect zset";
        out_err(out, RES_BAD_TYP);
        return;
    }
    if(zset == &k_empty_zset)
    {
        // key not found: no score
        out_nil(out);
        return;
    }
    ZNode *znode = zset_lookup(zset, name.data(), name.size());
    if(!znode)
    {
        out_nil(out);
        return;
    }
    out_dbl(out, znode->score);
}
static void do_zquery(vector<string> &cmd, Buffer &out)
{
    double score = 0;
    if(!str2dbl(cmd[2], score))
    {
        err_msg = "expect float";
        out_err(out, RES_BAD_ARG);
        return;
    }
    const string &name = cmd[3];
    int64_t offset = 0;
    int64_t limit = 0;
    if(!str2int(cmd[4], offset) || !str2int(cmd[5], limit))
    {
        err_msg = "expect int";
        out_err(out, RES_BAD_ARG);
        return;
    }

    ZSet *zset = expect_zset(cmd[1]);
    if(!zset)
    {
        err_msg = "expect zset";
        out_err(out, RES_BAD_TYP);
        return;
    }
    if(zset == &k_empty_zset)
    {
        // key not found: empty result
        out_arr(out, 0);
        return;
    }
    if(limit <= 0)
    {
        out_arr(out, 0);
        return;
    }

    ZNode *znode = zset_seekge(zset, score, name.data(), name.size());
    znode = znode_offset(znode, offset);
    size_t ctx = out_begin_arr(out);
    int64_t n = 0;
    while(znode && n < limit)
    {
        out_str(out, (const uint8_t *)znode->name, znode->len);
        out_dbl(out, znode->score);
        znode = znode_offset(znode, +1);
        n += 2;
    }
    out_end_arr(out, ctx, (uint32_t)n);
}
// EXPIRE key seconds. 1 if the TTL was set, 0 if the key doesn't exist. Negative seconds removes the TTL
static void do_expire(vector<string> &cmd, Buffer &out)
{
    int64_t ttl = 0;
    if(!str2int(cmd[2], ttl) || ttl > INT64_MAX / 1000 || ttl < INT64_MIN / 1000)
    {
        // time not valid
        err_msg = "expect int";
        out_err(out, RES_BAD_ARG);
        return;
    }
    Entry query;    // lookup key only: stack is enough
    query.key = cmd[1];
    query.node.hcode = str_hash((const uint8_t *)query.key.data(), query.key.size());
    HNode *res = hm_lookup(&kv.db, &query.node, entry_eq);
    if(!res)
    {
        // key not found
        out_int(out, 0);
        return;
    }
    Entry *ent = container_of(res, Entry, node);
    entry_set_ttl(ent, ttl*1000);
    out_int(out, 1);
}
// TTL key. Seconds left, -1 if the key has no TTL, -2 if the key doesn't exist
static void do_ttl(const string &key, Buffer &out)
{
    Entry query;    // lookup key only: stack is enough
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *res = hm_lookup(&kv.db, &query.node, entry_eq);
    if(!res)
    {
        // key not found
        out_int(out, -2);
        return;
    }
    Entry *ent = container_of(res, Entry, node);
    if(ent->heap_idx == (size_t)-1)
    {
        // No TTL
        out_int(out, -1);
        return;
    }
    // time left for ttl expiry
    uint64_t expire_at = heap[ent->heap_idx].val;
    uint64_t now_ms = get_monotonic_msec();
    // If deletion is due, dont wrap it.
    uint64_t left_ms = expire_at > now_ms ? expire_at - now_ms : 0;
    out_int(out, (int64_t)((left_ms + 500) / 1000));    // ms to seconds, rounded to nearest second.
}
// PERSIST key. 1 if a TTL was removed, 0 if the key doesn't exist or has no TTL
static void do_persist(const string &key, Buffer &out)
{
    Entry query;    // lookup key only: stack is enough
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *res = hm_lookup(&kv.db, &query.node, entry_eq);
    if(!res)
    {
        // key not found. Nothing changed, same reply as no TTL
        out_int(out, 0);
        return;
    }
    Entry *ent = container_of(res, Entry, node);
    if(ent->heap_idx == (size_t)-1)
    {
        // Already persist
        out_int(out, 0);
        return;
    }
    entry_set_ttl(ent, -1);
    out_int(out, 1);
}
static void process_request(vector<string> &cmds, Buffer &out)
{
    size_t ncmd = cmds.size();
    if(ncmd == 2 && cmds[0] == "get")
    {
        do_get(cmds[1], out);
    }
    else if(ncmd == 3 && cmds[0] == "set")
    {
        do_set(cmds[1], cmds[2], out);
    }
    else if (ncmd == 2 && cmds[0] == "del") 
    {
        do_del(cmds[1], out);
    }
    else if(ncmd == 1 && cmds[0] == "keys")
    {
        do_keys(out);
    }
    else if(ncmd == 4 && cmds[0] == "zadd")
    {
        do_zadd(cmds, out);
    }
    else if(ncmd == 3 && cmds[0] == "zrem")
    {
        do_zrem(cmds, out);
    }
    else if(ncmd == 3 && cmds[0] == "zscore")
    {
        do_zscore(cmds, out);
    }
    else if(ncmd == 6 && cmds[0] == "zquery")
    {
        do_zquery(cmds, out);
    }
    else if(ncmd == 3 && cmds[0] == "expire")
    {
        do_expire(cmds, out);
    }
    else if(ncmd == 2 && cmds[0] == "ttl")
    {
        do_ttl(cmds[1], out);
    }
    else if(ncmd == 2 && cmds[0] == "persist")
    {
        do_persist(cmds[1], out);
    }
    else 
    {
        err_msg = "Invalid cmd type";
        out_err(out, RES_ERR);
    }
}
static void reserve_header(Buffer &buff, size_t &init_len)
{
    init_len = buff.size();
    buff_append_u32(buff, 0);
}
static void fill_header(Buffer &buff, size_t init_len)
{
    size_t curr_len = buff.size();
    size_t msg_size = curr_len - init_len - 4;
    uint8_t *header_begin = buff.end() - (curr_len - init_len);
    if (msg_size > max_size_msg)
    {
        buff_truncate(buff, init_len + 4);
        err_msg = "Response too big";
        out_err(buff, RES_TOO_BIG);
        msg_size = buff.size() - init_len - 4;
    }
    memcpy(header_begin, (uint32_t *)&msg_size, 4);
}
static bool try_one_request(struct Conn* conn)
{
    if(conn->incoming.size() < 4)
    {
        return false;
    }
    uint32_t len = 0;
    memcpy(&len, conn->incoming.data(), 4);
    // Client might be sending malicious data. if len is too large, might cause bit overflow in next check leading to processing of invalid data.
    if(len > max_size_msg)
    {
        fprintf(stderr, "too long msg len\n");
        conn->want_close = true;
        return false;  
    }
    if(conn->incoming.size() < 4 + len)
    {
        // fprintf(stdout, "Msg length not enough expected len [%d], current len [%zu]\n", len, (size_t)msg.size());
        return false;
    }

    uint8_t *request = conn->incoming.data() + 4;;

    vector<string> cmds;
    if(parse_req(request, len, cmds)){
        conn->want_close = true;
        return false;   // error
    }
    size_t init_len = 0;
    reserve_header(conn->outgoing, init_len);
    process_request(cmds, conn->outgoing);
    fill_header(conn->outgoing, init_len);

    // Remove last message from incoming queue
    buf_consume(conn->incoming, 4 + len);

    return true;

}
static void handle_write(struct Conn* conn)
{
    assert(conn->outgoing.size() > 0);
    int rv = write(conn->fd, conn->outgoing.data(), conn->outgoing.size());

    if (rv < 0 && errno == EAGAIN) {
        return;
    }
    if (rv < 0) {
        msg_errno("write() error");
        conn->want_close = true;  
        return;
    }

    // remove written data from outgoing queue
    buf_consume(conn->outgoing, (size_t)rv);

    // No more data. Check for read
    if (conn->outgoing.size() == 0) 
    {
        conn->want_read = true;
        conn->want_write = false;
    }
}
static void handle_read(struct Conn* conn)
{
    uint8_t buff[64*1024];
    ssize_t rv = read(conn->fd, buff, sizeof(buff));
    if(rv < 0 && errno == EAGAIN)
    {
        fprintf(stderr, "Read not ready for client fd [%d]\n", conn->fd);
        return;
    }
    if(rv < 0)
    {
        msg_errno("Read failed for client");
        conn->want_close = true;
        return;
    }
    if (rv == 0) 
    {
        if (conn->incoming.size() == 0) {
            fprintf(stderr, "client closed\n");
        } else {
            fprintf(stderr, "unexpected EOF\n");
        }
        conn->want_close = true;
        return; 
    }

    // store the incoming data in incoming buffer
    buff_append(conn->incoming, buff, (size_t)rv);

    while (try_one_request(conn)) {}

    if (conn->outgoing.size() > 0) {
        conn->want_read = false;
        conn->want_write = true;
        return handle_write(conn);
    }
}
static void conn_destroy(struct Conn* conn)
{
    (void)close(conn->fd);
    fd2Conn[conn->fd] = nullptr;
    dlist_detach(&conn->idle_node);
    delete conn;
}
/* Time left in ms till the nearest timer fires. Used as poll timeout. Two kinds of timers:
    idle conns (front of idle_list is the nearest) and key TTLs (heap root is the nearest).
    -1 if there are no timers at all so poll waits forever*/
static int32_t next_timer_ms()
{
    uint64_t next_ms = (uint64_t)-1;    // No timer yet
    // Idle conn timer
    if (!dlist_empty(&idle_list)) {
        struct Conn* conn = container_of(idle_list.next, Conn, idle_node);
        next_ms = conn->last_active_ms + k_idle_timeout_ms;
    }
    // Key TTL timer. Keep whichever is sooner
    if (!heap.empty() && heap[0].val < next_ms) {
        next_ms = heap[0].val;
    }
    if (next_ms == (uint64_t)-1) {
        return -1;  // No conns and no TTLs
    }
    uint64_t now_ms = get_monotonic_msec();
    if (next_ms <= now_ms) {
        return 0;   // Already expired. poll returns immediately
    }
    uint64_t wait_ms = next_ms - now_ms;
    // poll takes an int. A far TTL would overflow into a negative (= wait forever), so clamp it
    return wait_ms > INT32_MAX ? INT32_MAX : (int32_t)wait_ms;
}
/* Fire every timer that is due: close conns idle for more than k_idle_timeout_ms
    and delete keys whose TTL has passed*/
static void process_timers()
{
    uint64_t now_ms = get_monotonic_msec();
    // Idle conns. Front of the list expires first
    while (!dlist_empty(&idle_list)) {
        struct Conn* conn = container_of(idle_list.next, Conn, idle_node);
        uint64_t next_ms = conn->last_active_ms + k_idle_timeout_ms;
        if (next_ms > now_ms) {
            break;  // Not expired. Nothing more to close
        }
        fprintf(stderr, "removing idle connection: %d\n", conn->fd);
        conn_destroy(conn);
    }
    /* Key TTLs. Heap root expires first. Capped per call so a burst of keys expiring together
        can't stall the event loop. Leftovers stay due, so next_timer_ms returns 0 and we come back*/
    const size_t k_max_expire = 2000;
    size_t nexpired = 0;
    while (!heap.empty() && heap[0].val <= now_ms && nexpired < k_max_expire) {
        // ref points at the owner's heap_idx field. Step back from it to the Entry
        Entry *ent = container_of(heap[0].ref, Entry, heap_idx);
        HNode *node = hm_delete(&kv.db, &ent->node, entry_eq);
        entry_del(ent);     // Pops it off the heap, then frees it
        nexpired++;
    }
}
int main()
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0)
    {
        die("socket");
    }
    int val = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val));
    
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = ntohs(1234);
    addr.sin_addr.s_addr = ntohl(0);
    int rv = bind(fd, (const sockaddr *)&addr, sizeof(addr));
    if (rv) {
        die("bind()");
    }

    fd_set_nb(fd);

    rv = listen(fd, SOMAXCONN);

    dlist_init(&idle_list);    // Empty list, head points to itself. Must be done before first accept

    vector<struct pollfd> poll_args;
    while(true)
    {
        poll_args.clear();
        struct pollfd tpoll = {fd, POLLIN, 0};
        poll_args.push_back(tpoll);
        for(struct Conn* conn: fd2Conn)
        {
            if(!conn)
                continue;
            struct pollfd tpoll = {conn->fd, POLLERR, 0};
            if(conn->want_read)
                tpoll.events |= POLLIN;
            if(conn->want_write)
                tpoll.events |= POLLOUT;
            poll_args.push_back(tpoll);
        }
        int32_t timeout_ms = next_timer_ms();
        int rv = poll(poll_args.data(), (nfds_t)poll_args.size(), timeout_ms);
        if (rv < 0 && errno == EINTR) {
            continue;   // No need to abort. Process interrupted via kernel
        }
        if(rv < 0)
        {
            die("poll()"); // Invalid value. Error
        }
        if(poll_args[0].revents == POLLIN)
        {
            struct Conn* conn = handle_accept(poll_args[0].fd);
            if(conn)
            {
                if((int)fd2Conn.size() <= conn->fd)
                {
                    fd2Conn.resize(conn->fd + 1);
                }
                fd2Conn[conn->fd] = conn;
            }
        }
        for(size_t i=1; i<poll_args.size(); i++)
        {
            if(poll_args[i].revents == 0)
            {
                continue;
            }
            struct Conn* conn = fd2Conn[poll_args[i].fd];

            // Got activity on this conn. Reset its idle timer
            conn->last_active_ms = get_monotonic_msec();
            dlist_detach(&conn->idle_node);
            dlist_insert_before(&idle_list, &conn->idle_node);

            if(poll_args[i].revents & POLLIN)
            {
                assert(conn->want_read);
                handle_read(conn);
            }
            if(poll_args[i].revents & POLLOUT)
            {
                assert(conn->want_write);
                handle_write(conn);
            }
            if((poll_args[i].revents & POLLERR) || conn->want_close)
            {
                conn_destroy(conn);
            }
        }
        // Close conns idle for too long. Done after IO so conns with activity just now are not closed
        process_timers();
    }
    return 0;
}