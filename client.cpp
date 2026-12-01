#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/ip.h>
#include <string>
#include <vector>

using namespace std;


static void msg(const char *msg) {
    fprintf(stderr, "%s\n", msg);
}

static void die(const char *msg) {
    int err = errno;
    fprintf(stderr, "[%d] %s\n", err, msg);
    abort();
}

static int32_t read_full(int fd, char *buf, size_t n) {
    while (n > 0) {
        ssize_t rv = read(fd, buf, n);
        if (rv <= 0) {
            return -1;  // error, or unexpected EOF
        }
        assert((size_t)rv <= n);
        n -= (size_t)rv;
        buf += rv;
    }
    return 0;
}

static int32_t write_all(int fd, const char *buf, size_t n) {
    while (n > 0) {
        ssize_t rv = write(fd, buf, n);
        if (rv <= 0) {
            return -1;  // error
        }
        assert((size_t)rv <= n);
        n -= (size_t)rv;
        buf += rv;
    }
    return 0;
}

const size_t k_max_msg = 32 << 20;  // must match max_size_msg in server.cpp

static int32_t send_req(int fd, const vector<string> &cmd) {
    uint32_t len = 4;
    for (const string &s : cmd) {
        len += 4 + s.size();
    }
    if (len > k_max_msg) {
        return -1;
    }

    vector<char> wbuf(4 + len);     // on the heap: k_max_msg is too big for the stack
    memcpy(&wbuf[0], &len, 4);  // assume little endian
    uint32_t n = cmd.size();
    memcpy(&wbuf[4], &n, 4);
    size_t cur = 8;
    for (const string &s : cmd) {
        uint32_t p = (uint32_t)s.size();
        memcpy(&wbuf[cur], &p, 4);
        memcpy(&wbuf[cur + 4], s.data(), s.size());
        cur += 4 + s.size();
    }
    return write_all(fd, wbuf.data(), wbuf.size());
}

// value tags, must match the ones in server.cpp
enum {
    TAG_NIL = 0,    // nil
    TAG_ERR = 1,    // error code + msg
    TAG_STR = 2,    // string
    TAG_INT = 3,    // int64
    TAG_DBL = 4,    // double
    TAG_ARR = 5,    // array
    TAG_OK = 6,     // success, no payload
};

/* Print the serialized value at the start of `data`. Layouts:
    nil: TAG_NIL
    err: TAG_ERR|code(u8)|len(u32)|msg
    str: TAG_STR|len(u32)|bytes
    int: TAG_INT|int64
    dbl: TAG_DBL|double
    arr: TAG_ARR|n(u32)|value1|value2.....|valuen
    ok:  TAG_OK
   Returns the number of bytes the value takes up, or -1 if it is truncated or malformed. */
static int32_t print_response(const uint8_t *data, size_t size) {
    if (size < 1) {
        return -1;
    }
    switch (data[0]) {
    case TAG_NIL:
        printf("(nil)\n");
        return 1;
    case TAG_OK:
        printf("(ok)\n");
        return 1;
    case TAG_ERR: {
        const size_t hdr = 1 + 1 + 4;
        if (size < hdr) {
            return -1;
        }
        uint8_t code = data[1];
        uint32_t len = 0;
        memcpy(&len, &data[2], 4);
        if (len > size - hdr) {
            return -1;
        }
        printf("(err) %u %.*s\n", code, (int)len, (const char *)&data[hdr]);
        return (int32_t)(hdr + len);
    }
    case TAG_STR: {
        const size_t hdr = 1 + 4;
        if (size < hdr) {
            return -1;
        }
        uint32_t len = 0;
        memcpy(&len, &data[1], 4);
        if (len > size - hdr) {
            return -1;
        }
        printf("(str) %.*s\n", (int)len, (const char *)&data[hdr]);
        return (int32_t)(hdr + len);
    }
    case TAG_INT: {
        if (size < 1 + 8) {
            return -1;
        }
        int64_t val = 0;
        memcpy(&val, &data[1], 8);
        printf("(int) %lld\n", (long long)val);
        return 1 + 8;
    }
    case TAG_DBL: {
        if (size < 1 + 8) {
            return -1;
        }
        double val = 0;
        memcpy(&val, &data[1], 8);
        printf("(dbl) %g\n", val);
        return 1 + 8;
    }
    case TAG_ARR: {
        const size_t hdr = 1 + 4;
        if (size < hdr) {
            return -1;
        }
        uint32_t n = 0;
        memcpy(&n, &data[1], 4);
        printf("(arr) len=%u\n", n);
        size_t used = hdr;
        for (uint32_t i = 0; i < n; ++i) {
            int32_t rv = print_response(&data[used], size - used);
            if (rv < 0) {
                return rv;
            }
            used += (size_t)rv;
        }
        printf("(arr) end\n");
        return (int32_t)used;
    }
    default:
        return -1;      // unknown tag
    }
}

static int32_t read_res(int fd) {
    // 4 bytes header
    uint32_t len = 0;
    errno = 0;
    int32_t err = read_full(fd, (char *)&len, 4);  // assume little endian
    if (err) {
        if (errno == 0) {
            msg("EOF");
        } else {
            msg("read() error");
        }
        return err;
    }
    if (len > k_max_msg) {
        msg("too long");
        return -1;
    }

    // reply body, on the heap: k_max_msg is too big for the stack
    vector<uint8_t> body(len);
    err = read_full(fd, (char *)body.data(), len);
    if (err) {
        msg("read() error");
        return err;
    }

    // print the result: the body must be exactly one value
    int32_t rv = print_response(body.data(), body.size());
    if (rv < 0 || (size_t)rv != body.size()) {
        msg("bad response");
        return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        die("socket()");
    }

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = ntohs(1234);
    addr.sin_addr.s_addr = ntohl(INADDR_LOOPBACK);  // 127.0.0.1
    int rv = connect(fd, (const struct sockaddr *)&addr, sizeof(addr));
    if (rv) {
        die("connect");
    }

    vector<string> cmd;
    for (int i = 1; i < argc; ++i) {
        cmd.push_back(argv[i]);
    }
    int32_t err = send_req(fd, cmd);
    if (err) {
        goto L_DONE;
    }
    err = read_res(fd);
    if (err) {
        goto L_DONE;
    }

L_DONE:
    close(fd);
    return 0;
}