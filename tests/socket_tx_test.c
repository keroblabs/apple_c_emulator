#include "comm_host_interface.h"
#include "socket_library.h"
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s failed (errno=%d)\n", __FILE__, __LINE__, #condition, errno); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

enum { PAYLOAD_SIZE = 70000 };
static uint8_t payload[PAYLOAD_SIZE];
static uint8_t received[PAYLOAD_SIZE];
static int listener;
static atomic_bool block_comm_writes;
static atomic_bool comm_write_blocked;

void * mmalloc(size_t size, const char *file, int line)
{
    (void)file;
    (void)line;
    return malloc(size);
}

void mfree(void *data, const char *file, int line)
{
    (void)file;
    (void)line;
    free(data);
}

uint32_t __wrap_socket_listen_port(uint16_t port)
{
    (void)port;
    uint32_t fd = socket_listen_local_port(0);
    CHECK(fd != SOCKET_FAIL_LISTEN);
    listener = (int)fd;
    return fd;
}

int __real_socket_try_write(uint32_t socket, const uint8_t *buffer, uint32_t size);

int __wrap_socket_try_write(uint32_t socket, const uint8_t *buffer, uint32_t size)
{
    if (atomic_load(&block_comm_writes))
    {
        atomic_store(&comm_write_blocked, 1);
        return 0;
    }
    return __real_socket_try_write(socket, buffer, size);
}

static void wait_ms(unsigned ms)
{
    const struct timespec delay = { .tv_nsec = (long)ms * 1000000 };
    CHECK(nanosleep(&delay, NULL) == 0);
}

static void * read_payload(void *arg)
{
    int fd = *(const int *)arg;
    const struct timeval timeout = { .tv_sec = 2 };
    CHECK(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);

    wait_ms(20);
    for (size_t offset = 0; offset < sizeof(received);)
    {
        ssize_t count = recv(fd, received + offset, sizeof(received) - offset, 0);
        CHECK(count > 0);
        offset += (size_t)count;
    }
    return NULL;
}

static void check_write_all(void)
{
    int pair[2], buffer_size = 2048;
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    CHECK(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &buffer_size, sizeof(buffer_size)) == 0);

    pthread_t reader;
    CHECK(pthread_create(&reader, NULL, read_payload, &pair[1]) == 0);
    CHECK(socket_write_all(pair[0], payload, sizeof(payload), 2000) == sizeof(payload));
    CHECK(pthread_join(reader, NULL) == 0);
    CHECK(memcmp(payload, received, sizeof(payload)) == 0);
    close(pair[0]);
    close(pair[1]);
}

static void check_comm_tx(void)
{
    atomic_store(&block_comm_writes, 1);
    void * server = comm_interface_open(1);
    CHECK(server != NULL);

    struct sockaddr_in address;
    socklen_t address_size = sizeof(address);
    CHECK(getsockname(listener, (struct sockaddr *)&address, &address_size) == 0);
    int peer = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(peer >= 0);
    CHECK(connect(peer, (struct sockaddr *)&address, address_size) == 0);

    void * connection = NULL;
    for (unsigned i = 0; connection == NULL && i < 1000; i++)
    {
        connection = comm_interface_pool(server);
        if (connection == NULL) wait_ms(1);
    }
    CHECK(connection != NULL);

    uint32_t queued = comm_interface_buffer_tx(connection, payload, sizeof(payload));
    CHECK(queued == 16383);
    for (unsigned i = 0; !atomic_load(&comm_write_blocked) && i < 1000; i++) wait_ms(1);
    CHECK(atomic_load(&comm_write_blocked));
    CHECK(comm_interface_buffer_tx(connection, payload + queued, sizeof(payload) - queued) == 0);
    CHECK(!comm_interface_put_tx(connection, 0xFF));

    memset(received, 0, sizeof(received));
    pthread_t reader;
    CHECK(pthread_create(&reader, NULL, read_payload, &peer) == 0);
    atomic_store(&block_comm_writes, 0);

    while (queued < sizeof(payload))
    {
        uint32_t count = comm_interface_buffer_tx(connection, payload + queued, sizeof(payload) - queued);
        CHECK(count <= sizeof(payload) - queued);
        queued += count;
        if (count == 0) wait_ms(1);
    }
    CHECK(pthread_join(reader, NULL) == 0);
    CHECK(memcmp(payload, received, sizeof(payload)) == 0);

    close(peer);
    uint32_t status = 0;
    for (unsigned i = 0; status != INTERFACE_CHECK_FAIL && i < 1000; i++)
    {
        status = comm_interface_buffer_tx(connection, payload, 1);
        if (status != INTERFACE_CHECK_FAIL) wait_ms(1);
    }
    CHECK(status == INTERFACE_CHECK_FAIL);
    comm_interface_close(connection);
}

int main(void)
{
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (uint8_t)(i * 37 + i / 251);

    check_write_all();
    check_comm_tx();
    return EXIT_SUCCESS;
}
