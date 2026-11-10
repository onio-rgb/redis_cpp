#include <bits/stdc++.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/ip.h>
#include <assert.h>
#include "hashtable.h"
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
};

enum {
    RES_OK = 0,
    RES_ERR = 1,
    RES_NX = 2,
    RES_TOO_BIG = 3,
};

static struct {
    HMap db;
} kv;

struct Entry
{
    HNode node;
    string key;
    string val;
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
};

static bool entry_eq(HNode *lhs, HNode *rhs) {
    struct Entry *le = container_of(lhs, struct Entry, node);
    struct Entry *re = container_of(rhs, struct Entry, node);
    return le->key == re->key;
}

static uint64_t str_hash(const uint8_t *data, size_t len) {
    uint64_t h = 0xcbf29ce484222325ULL;      // FNV offset basis
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 0x100000001b3ULL;               // FNV prime
    }
    return h;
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
static void out_err(Buffer &buff, uint8_t err_code, const uint8_t *str, const size_t len)
{
    buff_append_u8(buff, TAG_ERR);
    buff_append_u8(buff, err_code);
    buff_append(buff, str, len);
}
static void out_str(Buffer &buff, const uint8_t *str, const size_t len)
{
    buff_append_u8(buff, TAG_STR);
    buff_append_u32(buff, (const uint32_t)len);
    buff_append(buff, str, len);
}
static void do_get(const string &key, Buffer &out)
{
    Entry query;    // lookup key only: stack is enough
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *res = hm_lookup(&kv.db, &query.node, entry_eq);
    if(res == NULL)
    {
        string err_msg = "Not found";
        out_err(out, RES_NX, (const uint8_t*)err_msg.data(), err_msg.size());
        return;
    }
    const string &val = container_of(res, Entry, node)->val;
    assert(val.size() <= max_size_msg);
    out_str(out, (const uint8_t *)val.data(), val.size());
}
static void do_set(const string &key, const string &val)
{
    Entry query;
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *res = hm_lookup(&kv.db, &query.node, entry_eq);
    if(res == NULL)
    {
        Entry *ent = new Entry;
        ent->key = key;
        ent->val = val;
        ent->node.hcode = query.node.hcode;
        hm_insert(&kv.db, &ent->node);
    }
    else
    {
        container_of(res, Entry, node)->val = val;
    }
}
static void do_del(const string &key)
{
    Entry query;
    query.key = key;
    query.node.hcode = str_hash((const uint8_t *)key.data(), key.size());
    HNode *res = hm_delete(&kv.db, &query.node, entry_eq);
    if (res) {
        delete container_of(res, Entry, node);
    }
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
        do_set(cmds[1], cmds[2]);
    }
    else if (ncmd == 2 && cmds[0] == "del") 
    {
        do_del(cmds[1]);
    } 
    else 
    {
        string err_msg = "Invalid cmd type";
        out_err(out, RES_ERR, (const uint8_t*)err_msg.data(), err_msg.size());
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
        string err_msg = "Response too big";
        out_err(buff, RES_TOO_BIG, (const uint8_t *)err_msg.data(), err_msg.size());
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
    size_t rv = read(conn->fd, buff, sizeof(buff));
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

    
    vector<struct Conn*> fd2Conn;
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
        int rv = poll(poll_args.data(), (nfds_t)poll_args.size(), -1);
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
                close(conn->fd);
                fd2Conn[conn->fd] = nullptr;
                delete conn;
            }
        }
    }
    return 0;
}