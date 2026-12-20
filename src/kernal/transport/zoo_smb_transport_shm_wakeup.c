/*******************************************************************************
 * Copyright (C) 2025, Basic Software Research Institute ltd
 * All rights reserved.
 * Product: ZOO
 * Module: Soft Message Bus
 * Component id: ZOO_SMB_TRANSPORT_SHM_WAKEUP
 * File name: zoo_smb_transport_shm_wakeup.c
 * Description: Cross-process wakeup channels for SHM transport.
 *              Uses POSIX AF_UNIX datagram sockets bound to deterministic
 *              filesystem paths so independent processes can wake each other's
 *              select() loop (local eventfd/socketpair are process-local).
 * History recorder:
 * Version   date           author            context
 * 1.0       2026-12-20     assistant         created for cross-process wakeup
 ******************************************************************************/

#include "zoo_smb_transport_shm_common.h"
#include "zoo_log.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/**
 * @brief Build the deterministic filesystem path for a wakeup channel key.
 * @param key Shared memory key identifying the channel.
 * @param out Output buffer for the socket path.
 * @param out_size Size of the output buffer.
 */
static void shm_wakeup_path(key_t key, char* out, size_t out_size)
{
    snprintf(out, out_size, "/tmp/.zoo_smb_wk_%08x", (unsigned int)((uint32_t)key & 0x7FFFFFFFu));
}

/**
 * @brief Create a non-blocking AF_UNIX datagram socket bound to a wakeup path.
 * @param key Channel key.
 * @return Bound socket fd, or -1 on failure.
 */
int shm_wakeup_channel_bind(key_t key)
{
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0)
    {
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        close(fd);
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    char path[sizeof(addr.sun_path)];
    shm_wakeup_path(key, path, sizeof(path));
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);

    /* Remove stale socket file left by a crashed owner before binding. */
    unlink(path);

    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0)
    {
        close(fd);
        return -1;
    }

    return fd;
}

/**
 * @brief Create a non-blocking sender socket connected to a wakeup path.
 * @param key Channel key.
 * @return Connected socket fd, or -1 on failure.
 */
int shm_wakeup_channel_connect(key_t key)
{
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0)
    {
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        close(fd);
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    char path[sizeof(addr.sun_path)];
    shm_wakeup_path(key, path, sizeof(path));
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0)
    {
        close(fd);
        return -1;
    }

    return fd;
}

/**
 * @brief Close a bound wakeup channel and remove its filesystem path.
 * @param fd Channel fd.
 * @param key Channel key.
 */
void shm_wakeup_channel_close(int fd, key_t key)
{
    if (fd < 0)
    {
        return;
    }

    close(fd);
    char path[108];
    shm_wakeup_path(key, path, sizeof(path));
    unlink(path);
}

/**
 * @brief Send a wakeup byte on a connected wakeup sender socket.
 *
 * Non-blocking; EAGAIN is treated as success since a previous wakeup is still
 * pending and the receiver will drain the queue.
 *
 * @param fd Sender socket fd.
 * @return 0 on success (including coalesced wakeups), -1 on failure.
 */
int shm_wakeup_notify_fd(int fd)
{
    if (fd < 0)
    {
        return -1;
    }

    uint8_t token = 1;
    ssize_t written = write(fd, &token, sizeof(token));
    if (written == (ssize_t)sizeof(token))
    {
        return 0;
    }

    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
    {
        return 0;
    }

    return -1;
}

/**
 * @brief Drain all pending wakeup datagrams from a bound channel.
 * @param fd Bound channel fd.
 */
void shm_wakeup_drain_fd(int fd)
{
    if (fd < 0)
    {
        return;
    }

    uint8_t buf[64];
    while (read(fd, buf, sizeof(buf)) > 0)
    {
        /* Keep draining until the socket is empty. */
    }
}

/**
 * @brief Claim the right to signal a pending wakeup via a shared flag.
 * @param flag Shared-memory flag.
 * @return ZOO_TRUE when no wakeup was pending and the caller should send one.
 */
ZOO_BOOL shm_wakeup_flag_acquire(volatile uint32_t* flag)
{
    if (!flag)
    {
        return ZOO_TRUE;
    }
    return __atomic_exchange_n(flag, 1u, __ATOMIC_ACQ_REL) == 0u ? ZOO_TRUE : ZOO_FALSE;
}

/**
 * @brief Clear the wakeup handshake flag before checking for data.
 * @param flag Shared-memory flag.
 */
void shm_wakeup_flag_release(volatile uint32_t* flag)
{
    if (!flag)
    {
        return;
    }
    __atomic_store_n(flag, 0u, __ATOMIC_RELEASE);
}

/**
 * @brief Arm the receiver side of a wakeup handshake before blocking.
 * @param armed Receiver armed flag.
 * @param pending Per-channel wakeup pending flag.
 */
void shm_wakeup_arm(volatile uint32_t* armed, volatile uint32_t* pending)
{
    if (pending)
    {
        __atomic_store_n(pending, 0u, __ATOMIC_RELEASE);
    }
    if (armed)
    {
        __atomic_store_n(armed, 1u, __ATOMIC_RELEASE);
    }
}

/**
 * @brief Disarm the receiver side once it resumes processing.
 * @param armed Receiver armed flag.
 */
void shm_wakeup_disarm(volatile uint32_t* armed)
{
    if (armed)
    {
        __atomic_store_n(armed, 0u, __ATOMIC_RELEASE);
    }
}

/**
 * @brief Decide whether a sender must emit a wakeup token.
 * @param armed Receiver armed flag.
 * @param pending Per-channel wakeup pending flag.
 * @return ZOO_TRUE when the caller should send the wakeup token.
 */
ZOO_BOOL shm_wakeup_should_notify(volatile uint32_t* armed, volatile uint32_t* pending)
{
    if (armed && __atomic_load_n(armed, __ATOMIC_ACQUIRE) == 0u)
    {
        return ZOO_FALSE;
    }
    if (!pending)
    {
        return ZOO_TRUE;
    }
    return shm_wakeup_flag_acquire(pending);
}
