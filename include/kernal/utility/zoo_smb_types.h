/*******************************************************************************
 * Copyright (C) 2025, Basic Software Research Institute ltd
 * All rights reserved.
 * Product: ZOO
 * Module: Soft Message Bus
 * Component id: ZOO_SMB_TYPES
 * File name: zoo_smb_types.h
 * Description: Common type definitions for ZOO SMB
 * History recorder:
 * Version   date           author            context
 * 1.0       2025-05-14     weiwang.sun         created
 ******************************************************************************/

#ifndef ZOO_SMB_TYPES_H
#define ZOO_SMB_TYPES_H
#ifdef __cplusplus
extern "C"
{
#endif
#include "zoo.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

    /**
     * @enum ZOO_SMB_NODE_TYPE_ENUM
     * @brief Role of an SMB node within the bus topology.
     *
     * The node role determines the runtime behavior and allowed interactions for
     * a participant in the SMB communication graph.
     */
    typedef enum
    {
        ZOO_SMB_NODE_TYPE_CLIENT = 0,
        ZOO_SMB_NODE_TYPE_SERVER = 1,
        ZOO_SMB_NODE_TYPE_PUBLISHER = 2,
        ZOO_SMB_NODE_TYPE_SUBSCRIBER = 3,
        ZOO_SMB_NODE_TYPE_DISCOVERY = 4,
        ZOO_SMB_NODE_TYPE_MAX
    } ZOO_SMB_NODE_TYPE_ENUM;

    /**
     * @enum ZOO_SMB_TRANSPORT_TYPE_ENUM
     * @brief Transport backend selected for SMB communication.
     *
     * Each value represents one of the supported message transport mechanisms,
     * ranging from UDP and TCP to shared-memory-backed local delivery.
     */
    typedef enum
    {
        ZOO_SMB_TRANSPORT_TYPE_MIN = 0,
        ZOO_SMB_TRANSPORT_TYPE_UDP = 1,
        ZOO_SMB_TRANSPORT_TYPE_UDP_BROADCAST = 2,
        ZOO_SMB_TRANSPORT_TYPE_TCP = 3,
        ZOO_SMB_TRANSPORT_TYPE_SHM = 4,
        ZOO_SMB_TRANSPORT_TYPE_MQTT = 5,
        ZOO_SMB_TRANSPORT_TYPE_DEFAULT = ZOO_SMB_TRANSPORT_TYPE_UDP, /**< Default transport type */
        ZOO_SMB_TRANSPORT_TYPE_MAX = 6,
    } ZOO_SMB_TRANSPORT_TYPE_ENUM;

    /**
     * @brief Callback signature used for node message delivery and dispatch.
     *
     * The handler receives the message identifier, sender metadata, timestamp,
     * and payload so the caller can dispatch or handle the event.
     *
     * @param user_data Caller-provided context passed to the handler.
     * @param msg_id Message identifier for dispatch and matching.
     * @param request_id Correlation identifier for request/response tracking.
     * @param timestamp Monotonic or wall-clock timestamp associated with the event.
     * @param sender Sender identity or endpoint tag.
     * @param payload Pointer to the message payload bytes.
     * @param payload_size Length of the payload in bytes.
     * @return Non-zero value when the callback handles or accepts the message.
     */
    typedef int (*ZOO_SMB_MSG_HANDLER)(void* user_data, uint32_t msg_id, uint64_t request_id, uint64_t timestamp, const char* sender, const void* payload, size_t payload_size);

/**
 * @brief Returns the string name for an SMB node role.
 * @param type Node type to stringify.
 */
#define ZOO_SMB_NODE_TYPE_TO_STRING(type) (                                                             \
    (type) == ZOO_SMB_NODE_TYPE_CLIENT ? "CLIENT" : (type) == ZOO_SMB_NODE_TYPE_SERVER   ? "SERVER"     \
                                                : (type) == ZOO_SMB_NODE_TYPE_PUBLISHER  ? "PUBLISHER"  \
                                                : (type) == ZOO_SMB_NODE_TYPE_SUBSCRIBER ? "SUBSCRIBER" \
                                                : (type) == ZOO_SMB_NODE_TYPE_MAX        ? "MAX"        \
                                                                                         : "UNKNOWN")
/**
 * @brief Returns the string name for an SMB transport backend.
 * @param type Transport type to stringify.
 */
#define ZOO_SMB_TRANSPORT_TYPE_TO_STRING(type) (                                                                    \
    (type) == ZOO_SMB_TRANSPORT_TYPE_UDP ? "UDP" : (type) == ZOO_SMB_TRANSPORT_TYPE_UDP_BROADCAST ? "UDP_BROADCAST" \
                                               : (type) == ZOO_SMB_TRANSPORT_TYPE_TCP             ? "TCP"           \
                                               : (type) == ZOO_SMB_TRANSPORT_TYPE_SHM             ? "SHM"           \
                                               : (type) == ZOO_SMB_TRANSPORT_TYPE_MQTT            ? "MQTT"          \
                                               : (type) == ZOO_SMB_TRANSPORT_TYPE_MIN             ? "MIN"           \
                                               : (type) == ZOO_SMB_TRANSPORT_TYPE_MAX             ? "MAX"           \
                                                                                                  : "UNKNOWN")

// ==============================================================================
// UTILITY MACROS
// ==============================================================================

/**
 * @brief SMB-specific utility macros
 */
#define ZOO_SMB_UNUSED(x) ZOO_UNUSED(x)
#define ZOO_SMB_SLEEP_MS(ms) ZOO_SLEEP_MS(ms)
#define ZOO_SMB_SLEEP_US(us) ZOO_SLEEP_US(us)

/**
 * @brief Pointer validation macros
 */
#define ZOO_SMB_VALIDATE_PTR(ptr, ret_val) \
    do { \
        if ((ptr) == NULL) { \
            ZOO_LOG_ERROR("NULL pointer validation failed: " #ptr); \
            return (ret_val); \
        } \
    } while(0)

#define ZOO_SMB_VALIDATE_PTR_RETURN_VOID(ptr) \
    do { \
        if ((ptr) == NULL) { \
            ZOO_LOG_ERROR("NULL pointer validation failed: " #ptr); \
            return; \
        } \
    } while(0)

#ifdef __cplusplus
}
#endif

#endif /* ZOO_SMB_TYPES_H */
