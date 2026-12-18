#include "socket_library.h"
#ifdef UNIX
#include <stdio.h>
#include <stdlib.h>

#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netdb.h>
#include <errno.h>
#include <arpa/inet.h>
#include <limits.h>
#include <poll.h>
#include <time.h>

///////////////////////////////////////////////////////////////////////////

#define SOCKET                  int

///////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////

int setNonblocking(int fd)
{

    int flags;

    /* If they have O_NONBLOCK, use the Posix way to do it */
#if defined(O_NONBLOCK)
    /* Fixme: O_NONBLOCK is defined but broken on SunOS 4.1.x and AIX 3.2.5. */
    if (-1 == (flags = fcntl(fd, F_GETFL, 0)))
        flags = 0;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
#else
    /* Otherwise, use the old way of doing it */
    flags = 1;
    return ioctl(fd, FIOBIO, &flags);
#endif
}

void socket_library_init(void)
{
}

void socket_close_port(uint32_t socket)
{
    close(socket);
}

static uint32_t listen_on(uint32_t address, uint16_t port)
{
    struct	    sockaddr_in channel;
    int		    b, l, on;
    SOCKET      _l_socket;

	//---- Build address structure to bind to socket.--------
	memset(&channel, 0, sizeof(channel));// zerochannel
	channel.sin_family = AF_INET;
	channel.sin_addr.s_addr = htonl(address);
	channel.sin_port = htons(port);

	// ---- create SOCKET--------------------------------------
	_l_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (_l_socket < 0)
	{
		printf("socket error %d\r\n", errno);
		return (uint32_t)SOCKET_FAIL_LISTEN;
	}

    on = 1;
	setsockopt(_l_socket, SOL_SOCKET, SO_REUSEADDR, (char *) &on, sizeof(on));
    if (setNonblocking(_l_socket) < 0)
    {
        perror("Setting listener nonblocking");
        close(_l_socket);
        return SOCKET_FAIL_LISTEN;
    }

	//---------------------------------------------------------

	//---- BIND socket ----------------------------------------
	b = bind(_l_socket, (struct sockaddr *) &channel, sizeof(channel));
	if (b < 0)
	{
		printf("bind error %d\r\n", errno);
		close(_l_socket);
		return (uint32_t)SOCKET_FAIL_LISTEN;
	}
	//----------------------------------------------------------

	//---- LISTEN socket ----------------------------------------
	l = listen(_l_socket, QUEUE_SIZE);                 // specify queue size
	if (l < 0)
	{
		printf("listen error %d\r\n", errno);
		close(_l_socket);
        return (uint32_t)SOCKET_FAIL_LISTEN;
	}

    return (uint32_t)_l_socket;
}

uint32_t socket_listen_port(uint16_t port)
{
    return listen_on(INADDR_ANY, port);
}

uint32_t socket_listen_local_port(uint16_t port)
{
    return listen_on(INADDR_LOOPBACK, port);
}

uint32_t socket_accept_port(uint32_t socket)
{
    SOCKET sa;

    sa = accept(socket, NULL, NULL);                  // block for connection request
    if ((int)sa < 0)
    {
        // 10035 = no connection accepted yet
        if ((errno != 10035) && (errno != 35) && (errno != 11))
        {
            printf("accept error %d \r\n", errno);
            return SOCKET_FAIL_LISTEN;
        }

        // not connected yet
        return SOCKET_NOT_READY;
    }

    return (uint32_t)sa;
}

uint32_t socket_connect_addr(uint8_t * ip_addr, uint16_t port)
{
    SOCKET      sa;
    struct	    sockaddr_in channel;
    int		    b;
    uint32_t    ip_32;

    ip_32 = ip_addr[0];
    ip_32 = (ip_32 << 8) | ip_addr[1];
    ip_32 = (ip_32 << 8) | ip_addr[2];
    ip_32 = (ip_32 << 8) | ip_addr[3];

    sa = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sa < 0)
    {
        printf("socket error %d\r\n", errno);
        return 0;
    }

    //---- Build address structure to bind to socket.--------
	memset(&channel, 0, sizeof(channel));// zerochannel
	channel.sin_family = AF_INET;
    channel.sin_addr.s_addr = htonl(ip_32);
	channel.sin_port = htons(port);

    setNonblocking(sa);

    b = connect(sa, (struct sockaddr *) &channel, sizeof(channel));
	if (b < 0)
	{
		printf("connect error %d\r\n", errno);
        close(sa);
		return 0;
	}

    return (uint32_t)sa;
}

int socket_read_data(uint32_t socket, uint8_t *buffer, uint32_t max_size)
{
    int num_bytes_present = 0;

    if (ioctl(socket, FIONREAD, &num_bytes_present) < 0)
    {
        perror("Checking available socket data");
        return -1;
    }

    if (num_bytes_present > 0 && buffer != NULL)
    {
        ssize_t received = recv(socket, buffer, MIN((uint32_t)num_bytes_present, max_size), MSG_DONTWAIT);
        if (received < 0)
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
            perror("Reading socket data");
        }
        return (int)received;
    }

    return num_bytes_present;
}

bool_t socket_is_open(uint32_t socket)
{
    char probe = 0;
    int ret = recv(socket, &probe, 1, MSG_PEEK | MSG_DONTWAIT);

    if (ret > 0)
    {
        return TRUE;
    }

    if (ret == 0)
    {
        return FALSE;
    }

    if ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == EINTR))
    {
        return TRUE;
    }

    return FALSE;
}

static ssize_t socket_send(uint32_t socket, const uint8_t *buffer, uint32_t size)
{
    return send(socket, buffer, size, MSG_DONTWAIT | MSG_NOSIGNAL);
}

int socket_write_data(uint32_t socket, uint8_t *buffer, uint32_t size)
{
    ssize_t sent = socket_send(socket, buffer, size);
    if (sent < 0) perror("Writing socket data");
    else if ((size_t)sent != size) fputs("Incomplete socket write\n", stderr);
    return (int)sent;
}

int socket_try_write(uint32_t socket, const uint8_t *buffer, uint32_t size)
{
    if (size > INT_MAX)
    {
        errno = EMSGSIZE;
        return -1;
    }

    ssize_t sent = socket_send(socket, buffer, size);
    if (sent > 0 || (sent == 0 && size == 0)) return (int)sent;
    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
    if (sent == 0) errno = EPIPE;
    return -1;
}

static int monotonic_ms(uint64_t *ms)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) return -1;
    *ms = (uint64_t)time.tv_sec * 1000u + (uint64_t)time.tv_nsec / 1000000u;
    return 0;
}

int socket_write_all(uint32_t socket, const uint8_t *buffer, uint32_t size, uint32_t timeout_ms)
{
    if (size == 0) return 0;

    uint64_t now;
    if (monotonic_ms(&now) != 0) return -1;
    const uint64_t deadline = now + timeout_ms;
    uint32_t written = 0;
    bool_t wait = FALSE;
    struct pollfd fd = { .fd = (int)socket, .events = POLLOUT };

    for (;;)
    {
        if (wait)
        {
            int ready = poll(&fd, 1, (int)MIN(deadline - now, (uint64_t)INT_MAX));
            if (ready < 0 && errno != EINTR) return -1;
            if (ready > 0 && (fd.revents & (POLLERR | POLLHUP | POLLNVAL)))
            {
                errno = (fd.revents & POLLNVAL) ? EBADF : EPIPE;
                return -1;
            }
            wait = ready <= 0 || !(fd.revents & POLLOUT);
        }
        else
        {
            int sent = socket_try_write(socket, buffer + written, size - written);
            if (sent < 0) return -1;
            written += (uint32_t)sent;
            if (written == size) return (int)written;
            wait = sent == 0;
        }

        if (monotonic_ms(&now) != 0) return -1;
        if (now >= deadline)
        {
            errno = ETIMEDOUT;
            return -1;
        }
    }
}
#endif
