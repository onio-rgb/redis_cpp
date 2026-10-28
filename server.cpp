#include <bits/stdc++.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/ip.h>
#include <assert.h>
using namespace std;

#define MAX_CONN 16
#define max_size_msg 32 << 20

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
static void buf_append(Buffer &buf, const uint8_t *data, size_t len) {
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

// // Append to back (Member function)
//     void append(const uint8_t *input_data, size_t len) {
//         size_t tail_space = buffer_end - data_end;
//         size_t head_space = data_begin - buffer_begin;
//         size_t data_len = size();

//         if (tail_space < len) {
//             if (head_space + tail_space >= len) {
//                 if (data_len > 0) {
//                     memmove(buffer_begin, data_begin, data_len);
//                 }
//                 data_begin = buffer_begin;
//                 data_end = buffer_begin + data_len;
//             } else {
//                 size_t current_cap = buffer_end - buffer_begin;
//                 size_t new_cap = std::max(current_cap * 2, data_len + len + 512);

//                 std::vector<uint8_t> new_storage(new_cap);
//                 uint8_t *new_begin = new_storage.data();

//                 if (data_len > 0) {
//                     memcpy(new_begin, data_begin, data_len);
//                 }

//                 storage = std::move(new_storage);
//                 buffer_begin = storage.data();
//                 buffer_end = storage.data() + storage.capacity();
//                 data_begin = buffer_begin;
//                 data_end = buffer_begin + data_len;
//             }
//         }

//         memcpy(data_end, input_data, len);
//         data_end += len;
//     }
// };
static void buf_consume(Buffer &buf, size_t n)
{
    assert(n <= buf.size());
    buf.data_begin += n;
    if (buf.data_begin == buf.data_end) {
        buf.data_begin = buf.buff_begin;
        buf.data_end = buf.buff_begin;
    }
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

    const uint8_t *request = conn->incoming.data() + 4;;

    // %.*s to dynamically print the string/msg of the len specificed in first 4 bytes. 
    // This is to avoid reading past the end of buffer since raw n/w data cant be expected to contain \n
    printf("client says: len:%d data:%.*s\n",len, len < 100 ? len : 100, request);

    // Echo the same msg. Write to outgoing queue.
    buf_append(conn->outgoing, (const uint8_t *)&len, 4);
    buf_append(conn->outgoing, request, len);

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
    buf_append(conn->incoming, buff, (size_t)rv);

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