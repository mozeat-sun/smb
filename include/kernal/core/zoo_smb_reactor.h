/*******************************************************************************
 * Copyright (C) 2025, Basic Software Research Institute ltd
 * All rights reserved.
 * Product: ZOO
 * Module: Soft Message Bus
 * Component id: ZOO_SMB_REACTOR
 * File name: zoo_smb_reactor.h
 * Description: Unified reactor abstraction for SMB transports
 * History recorder:
 * Version   date           author            context
 * 1.0       2026-04-01     AI Assistant      created
 ******************************************************************************/

#ifndef ZOO_SMB_REACTOR_H
#define ZOO_SMB_REACTOR_H

#ifdef __cplusplus
extern "C"
{
#endif

#include "zoo_smb_error.h"
#include <stdint.h>

#if defined(__linux__)
#include <sys/epoll.h>
#else
#define EPOLLIN 0x001
#define EPOLLOUT 0x004
#define EPOLLERR 0x008
#define EPOLLHUP 0x010
#define EPOLLRDHUP 0x2000
#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_MOD 2
#define EPOLL_CTL_DEL 3
#define EPOLL_CLOEXEC 0x80000

/**
 * @brief Minimal epoll event descriptor used by the SMB reactor compatibility layer.
 *
 * This structure mirrors the subset of Linux epoll_event required by the SMB
 * transport abstraction when the host platform does not provide epoll support.
 */
struct epoll_event {
    uint32_t events;
    union {
        int fd;
        void* ptr;
    } data;
};

/**
 * @brief Compatibility wrapper for epoll_create1() when the target platform lacks it.
 *
 * @param flags Creation flags passed to the underlying OS API.
 * @return -1 and errno set to ENOSYS when epoll is unavailable.
 */
int epoll_create1(int flags);

/**
 * @brief Compatibility wrapper for epoll_ctl() when the target platform lacks it.
 *
 * @param epfd Reactor descriptor.
 * @param op Operation identifier.
 * @param fd File descriptor to update.
 * @param event Event definition to apply.
 * @return -1 and errno set to ENOSYS when epoll is unavailable.
 */
int epoll_ctl(int epfd, int op, int fd, struct epoll_event* event);

/**
 * @brief Compatibility wrapper for epoll_wait() when the target platform lacks it.
 *
 * @param epfd Reactor descriptor.
 * @param events Output event array.
 * @param maxevents Maximum event count.
 * @param timeout Timeout in milliseconds.
 * @return -1 and errno set to ENOSYS when epoll is unavailable.
 */
int epoll_wait(int epfd, struct epoll_event* events, int maxevents, int timeout);
#endif

    /**
     * @brief Add or modify fd in reactor backend.
     *
     * @param reactor_fd Backend reactor descriptor (e.g. epoll fd)
     * @param watched_fd Target socket/fd
     * @param events Backend event mask
     * @return ZOO_SMB_OK on success, error code otherwise
     */
    ZOO_ERROR_TYPE zoo_smb_reactor_watch_fd(int reactor_fd, int watched_fd, uint32_t events);

    /**
     * @brief Remove fd from reactor backend.
     *
     * @param reactor_fd Backend reactor descriptor
     * @param watched_fd Target socket/fd
     * @return ZOO_SMB_OK on success, error code otherwise
     */
    ZOO_ERROR_TYPE zoo_smb_reactor_unwatch_fd(int reactor_fd, int watched_fd);

    /**
     * @brief Wait for events from reactor backend.
     *
     * @param reactor_fd Backend reactor descriptor
     * @param out_events Event array buffer (backend-specific layout)
     * @param max_events Capacity of out_events array
     * @param timeout_ms Wait timeout in milliseconds
     * @param ready_count Output ready event count
     * @return ZOO_SMB_OK on success, error code otherwise
     */
    ZOO_ERROR_TYPE zoo_smb_reactor_wait(
        int reactor_fd,
        void* out_events,
        int max_events,
        int timeout_ms,
        int* ready_count);

#ifdef __cplusplus
}
#endif

#endif /* ZOO_SMB_REACTOR_H */
