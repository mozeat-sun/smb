/*******************************************************************************
 * Copyright (C) 2025, Basic Software Research Institute ltd
 * All rights reserved.
 * Product: ZOO
 * Module: Soft Message Bus
 * Component id: ZOO_SMB_SERVICE
 * File name: zoo_smb_service.h
 * Description: Service information structure for ZOO SMB
 *              This structure holds basic service information such as name, topic,
 *              address, port, transport type, last seen timestamp, online status,
 *              and broadcast interval.
 * History recorder:
 * Version   date           author            context
 * 1.0       2025-05-18     weiwang.sun       created
 ******************************************************************************/

#ifndef ZOO_SMB_SERVICE_H
#define ZOO_SMB_SERVICE_H

#ifdef __cplusplus
extern "C"
{
#endif

#include "zoo_smb_types.h"
#include "zoo_smb_error.h"
#include "zoo_list.h"
#include <stdint.h>

/**
 * @brief Maximum length of a human-readable SMB service name.
 */
#define MAX_SERVICE_NAME_LENGTH 64
/**
 * @brief Maximum length of a network address string used by a service record.
 */
#define MAX_SERVICE_ADDRESS_LENGTH 64
/**
 * @brief Maximum length of the logical topic or subject associated with a service.
 */
#define MAX_SERVICE_TOPIC_LENGTH 64
/**
 * @brief Maximum number of service records retained in a registry list.
 */
#define MAX_SERVICE_INFO_LIST_SIZE 256
/**
 * @brief Maximum length of a host fingerprint string used for same-host matching.
 */
#define MAX_SERVICE_HOST_FINGERPRINT_LENGTH 64
/**
 * @brief Maximum length of the shared-memory endpoint name used by a service.
 */
#define MAX_SERVICE_SHM_ENDPOINT_LENGTH 64

/**
 * @brief Shared-memory transport capability bit for service matching.
 */
#define ZOO_SMB_SERVICE_CAPABILITY_SHM (1U << 0)
/**
 * @brief TCP transport capability bit for service matching.
 */
#define ZOO_SMB_SERVICE_CAPABILITY_TCP (1U << 1)
/**
 * @brief UDP transport capability bit for service matching.
 */
#define ZOO_SMB_SERVICE_CAPABILITY_UDP (1U << 2)

    /**
     * @typedef ZOO_SMB_SERVICE_HANDLE
     * @brief Opaque handle to an SMB service record.
     *
     * A service record aggregates the identity, transport selection, and liveness
     * state used by the service manager and discovery runtime.
     */
    typedef struct ZOO_SMB_SERVICE_STRUCT* ZOO_SMB_SERVICE_HANDLE;

    /**
     * @enum ZOO_SMB_SERVICE_TYPE_ENUM
     * @brief Category of a discovered or registered SMB service record.
     *
     * The service category describes how the descriptor is used by the registry,
     * discovery engine, or broadcast subsystem.
     */
    typedef enum ZOO_SMB_SERVICE_TYPE_ENUM
    {
        ZOO_SMB_SERVICE_TYPE_DISCOVERY,    /**< Service advertisement used by discovery */
        ZOO_SMB_SERVICE_TYPE_REGISTRATION, /**< Service registration entry stored in the registry */
        ZOO_SMB_SERVICE_TYPE_BROADCAST,    /**< Service record used for repeated broadcast announcements */
        ZOO_SMB_SERVICE_TYPE_MAX
    } ZOO_SMB_SERVICE_TYPE_ENUM;

    /**
     * @struct ZOO_SMB_SERVICE_STRUCT
     * @brief Canonical service metadata record used by the SMB registry.
     *
     * The structure captures the endpoint identity, transport binding, and
     * liveness information required to advertise, discover, match, and track a
     * peer in the SMB service graph.
     */
    typedef struct ZOO_SMB_SERVICE_STRUCT
    {
        ZOO_SMB_SERVICE_TYPE_ENUM service_type;     /**< Type of the service */
        char name[MAX_SERVICE_NAME_LENGTH];         /**< Service name */
        char topic[MAX_SERVICE_TOPIC_LENGTH];       /**< Service topic */
        char address[MAX_SERVICE_ADDRESS_LENGTH];   /**< Service address */
        int port;                                   /**< Service port */
        char multicast_address[MAX_SERVICE_ADDRESS_LENGTH]; /**< Multicast address, if applicable */
        int multicast_port;                         /**< Multicast port, if applicable */
        ZOO_SMB_TRANSPORT_TYPE_ENUM transport_type; /**< Transport type. */
        char host_fingerprint[MAX_SERVICE_HOST_FINGERPRINT_LENGTH]; /**< Host identity hint for same-host resolution. */
        uint32_t transport_capabilities;            /**< Capability bitmask (ZOO_SMB_SERVICE_CAPABILITY_*). */
        char shm_endpoint[MAX_SERVICE_SHM_ENDPOINT_LENGTH]; /**< Optional SHM endpoint/channel hint. */
        uint64_t last_seen;                         /**< Last discovery timestamp */
        ZOO_BOOL is_online;                             /**< Service online status */
        ZOO_BOOL is_server;                             /**< Service server status */
        ZOO_BOOL is_publisher;                          /**< Service publisher status */
        uint32_t broadcast_interval_ms;             /**< Broadcast interval in milliseconds */
    } ZOO_SMB_SERVICE_STRUCT;

    /**
     * @brief Creates and initializes a new SMB service record.
     *
     * The returned handle contains the basic publishing metadata required by the
     * service manager and discovery runtime to advertise, match, and track a
     * service endpoint.
     *
     * @param service_type Service category represented by the record.
     * @param name Human-readable service name.
     * @param topic Logical topic or subject associated with the service.
     * @param address Primary endpoint address used for service communication.
     * @param port Primary endpoint port.
     * @param multicast_address Optional multicast group address, or NULL when not used.
     * @param multicast_port Optional multicast port, or 0 when not used.
     * @param transport_type Underlying transport selected for the service.
     * @param broadcast_interval_ms Period used for periodic service advertisements.
     * @return Newly allocated service handle, or NULL on allocation failure.
     */
    ZOO_SMB_SERVICE_HANDLE zoo_smb_create_service(
        ZOO_SMB_SERVICE_TYPE_ENUM service_type,
        const char* name,
        const char* topic,
        const char* address,
        int port,
        const char* multicast_address,
        int multicast_port,
        ZOO_SMB_TRANSPORT_TYPE_ENUM transport_type,
        uint32_t broadcast_interval_ms);

    /**
     * @brief Registers a service record in the SMB service registry.
     *
     * The function appends the service descriptor to the supplied registry list if
     * the handle is valid and the record is not already represented.
     *
     * @param service_list Registry list that owns the service entries.
     * @param service Service record to register.
     * @return ZOO_ERROR_TYPE indicating whether registration succeeded.
     */
    ZOO_ERROR_TYPE zoo_smb_register_service(
        ZOO_LIST_HANDLE service_list,
        ZOO_SMB_SERVICE_HANDLE service);

    /**
     * @brief Removes a previously registered service descriptor from the registry.
     *
     * The function removes the matching record from the service list and releases
     * any registry-associated bookkeeping for that entry.
     *
     * @param service_list Registry containing the service entry.
     * @param service Service record to remove from the registry.
     */
    void zoo_smb_unregister_service(
        ZOO_LIST_HANDLE service_list,
        ZOO_SMB_SERVICE_HANDLE service);

    /**
     * @brief Releases the memory and runtime state owned by a service record.
     *
     * After destruction, the handle becomes invalid and must not be used until a
     * new instance is created.
     *
     * @param service Service handle to destroy.
     */
    void zoo_smb_destroy_service(
        ZOO_SMB_SERVICE_HANDLE service);

    /**
     * @brief Removes a service entry from the registry and destroys its handle.
     *
     * This helper combines registry removal and object deallocation so callers
     * do not need to manage list cleanup and object cleanup separately.
     *
     * @param service_list Registry list that owns the service entry.
     * @param service Service handle to remove and destroy.
     */
    void zoo_smb_destroy_service_and_remove(
        ZOO_LIST_HANDLE service_list,
        ZOO_SMB_SERVICE_HANDLE service);

    /**
     * @brief Releases all service records in a registry list.
     *
     * This helper destroys each entry in the list and clears the registry-owned
     * storage associated with the list.
     *
     * @param service_list Registry list to destroy.
     */
    void zoo_smb_destroy_service_list(
        ZOO_LIST_HANDLE service_list);

    /**
     * @brief Finds a service record by name in the registry list.
     *
     * @param service_list Registry list to search.
     * @param service_name Name of the service to locate.
     * @return Matching service handle, or NULL when no record matches.
     */
    ZOO_SMB_SERVICE_HANDLE zoo_smb_find_service(
        ZOO_LIST_HANDLE service_list,
        const char* service_name);

    /**
     * @brief Copies the content of one service descriptor into another.
     *
     * This helper is used to clone an existing service record into a fresh
     * destination handle without changing the source instance.
     *
     * @param from Source service descriptor to copy.
     * @param to Destination service descriptor that receives the data.
     */
    void zoo_smb_service_copy(
        const ZOO_SMB_SERVICE_HANDLE from,
        ZOO_SMB_SERVICE_HANDLE to);

    /**
     * @brief Duplicates a service descriptor into a new handle.
     *
     * The returned handle contains a snapshot of the source service metadata and
     * may be managed independently from the original instance.
     *
     * @param service Source service handle to clone.
     * @return Duplicated service handle, or NULL if the copy fails.
     */
    ZOO_SMB_SERVICE_HANDLE zoo_smb_service_duplicate(
        ZOO_SMB_SERVICE_HANDLE service);

    /**
     * @brief Updates the service address field.
     *
     * The address is used by the registry and discovery runtime to determine where
     * a peer can be reached.
     *
     * @param service Service handle to update.
     * @param address Address string to store in the service descriptor.
     */
    void zoo_smb_service_set_address(
        ZOO_SMB_SERVICE_HANDLE service,
        const char* address);

    /**
     * @brief Updates the service port field.
     *
     * @param service Service handle to update.
     * @param port Port number to store in the descriptor.
     */
    void zoo_smb_service_set_port(
        ZOO_SMB_SERVICE_HANDLE service,
        int port);

    /**
     * @brief Updates the periodic service advertisement interval.
     *
     * A shorter interval increases discovery responsiveness at the cost of more
     * network traffic; a longer interval reduces overhead.
     *
     * @param service Service handle to update.
     * @param broadcast_interval_ms Advertisement interval in milliseconds.
     */
    void zoo_smb_service_set_broadcast_interval(
        ZOO_SMB_SERVICE_HANDLE service,
        uint32_t broadcast_interval_ms);

    /**
     * @brief Records when the service was last observed.
     *
     * The timestamp is used by liveness checks and stale-entry cleanup logic.
     *
     * @param service Service handle to update.
     * @param last_seen Last seen timestamp in milliseconds.
     */
    void zoo_smb_service_set_last_seen(
        ZOO_SMB_SERVICE_HANDLE service,
        uint64_t last_seen);

    /**
     * @brief Updates the service online state.
     *
     * @param service Service handle to update.
     * @param is_online New online status flag.
     */
    void zoo_smb_service_set_online_status(
        ZOO_SMB_SERVICE_HANDLE service,
        ZOO_BOOL is_online);

    /**
     * @brief Updates the transport type used by the service.
     *
     * @param service Service handle to update.
     * @param transport_type Transport mode used for communication.
     */
    void zoo_smb_service_set_transport_type(
        ZOO_SMB_SERVICE_HANDLE service,
        ZOO_SMB_TRANSPORT_TYPE_ENUM transport_type);

    /**
     * @brief Retrieves the service name string.
     *
     * @param service Service handle to query.
     * @return Pointer to the null-terminated service name, or NULL if invalid.
     */
    const char* zoo_smb_service_get_name(
        ZOO_SMB_SERVICE_HANDLE service);

    /**
     * @brief Sets the service classification category.
     *
     * @param service Service handle to update.
     * @param service_type Category to assign to the service record.
     */
    void zoo_smb_service_set_type(
        ZOO_SMB_SERVICE_HANDLE service,
        ZOO_SMB_SERVICE_TYPE_ENUM service_type);
#ifdef __cplusplus
}
#endif

#endif /* ZOO_SMB_SERVICE_H */
