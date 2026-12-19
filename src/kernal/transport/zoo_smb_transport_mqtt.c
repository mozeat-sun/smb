/*******************************************************************************
 * Copyright (C) 2025, ZOO Ltd
 * All rights reserved.
 * Product: ZOO
 * Module: Soft Message Bus
 * Component ID: ZOO_SMB_TRANSPORT_MQTT
 * File name: zoo_smb_transport_mqtt.c
 * Description: Optional MQTT 3.1.1 client transport implementation
 * History recorder:
 * Version   date           author            context
 * 1.0       2026-12-19     copilot           created
 ******************************************************************************/

#include "zoo_smb_transport_mqtt.h"
#include "zoo_smb_transport.h"
#include "zoo_smb_qos.h"
#include "zoo_memory_pool.h"
#include "zoo_log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MQTT_PROTOCOL_LEVEL 4
#define MQTT_MAX_PACKET_SIZE 65535U
#define MQTT_MAX_SUBSCRIPTIONS 64U
#define MQTT_MAX_PENDING 256U
#define MQTT_RECEIVE_POLL_MS 100
#define MQTT_CONNECT_PACKET_TYPE 0x10
#define MQTT_CONNACK_PACKET_TYPE 0x20
#define MQTT_PUBLISH_PACKET_TYPE 0x30
#define MQTT_PUBACK_PACKET_TYPE 0x40
#define MQTT_SUBSCRIBE_PACKET_TYPE 0x82
#define MQTT_SUBACK_PACKET_TYPE 0x90
#define MQTT_UNSUBSCRIBE_PACKET_TYPE 0xA2
#define MQTT_UNSUBACK_PACKET_TYPE 0xB0
#define MQTT_PINGREQ_PACKET_TYPE 0xC0
#define MQTT_PINGRESP_PACKET_TYPE 0xD0
#define MQTT_DISCONNECT_PACKET_TYPE 0xE0

/**
 * @brief MQTT subscription retained for reconnect replay.
 */
typedef struct
{
    char topic[MAX_TRANSPORT_TOPIC_LENGTH];
    ZOO_BOOL active;
} MQTT_SUBSCRIPTION_STRUCT;

/**
 * @brief Correlation record for an outstanding MQTT packet.
 */
typedef struct
{
    uint16_t packet_id;
    ZOO_SMB_MSG_TYPE_ENUM msg_type;
    uint32_t msg_id;
    uint64_t request_id;
    char sender[32];
    char topic[MAX_TRANSPORT_TOPIC_LENGTH];
    ZOO_BOOL active;
} MQTT_PENDING_STRUCT;

/**
 * @brief Private MQTT transport runtime state.
 */
typedef struct
{
    ZOO_SMB_TRANSPORT_STRUCT* transport;
    const ZOO_SMB_TRANSPORT_CONFIG_STRUCT* config;
    ZOO_MUTEX_T mutex;
    atomic_bool running;
    atomic_bool connected;
    atomic_bool exited;
    int socket_fd;
    uint16_t next_packet_id;
    uint64_t last_activity_ms;
    MQTT_SUBSCRIPTION_STRUCT subscriptions[MQTT_MAX_SUBSCRIPTIONS];
    MQTT_PENDING_STRUCT pending[MQTT_MAX_PENDING];
} MQTT_TRANSPORT_IMPL;

/**
 * @brief Get the current monotonic time in milliseconds.
 * @return Monotonic timestamp in milliseconds, or zero on clock failure.
 */
static uint64_t mqtt_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return ((uint64_t)ts.tv_sec * 1000U) + ((uint64_t)ts.tv_nsec / 1000000U);
}

/**
 * @brief Encode an MQTT remaining-length value.
 * @param[in] value Unsigned MQTT remaining length.
 * @param[out] out Buffer receiving the encoded bytes.
 * @param[in] capacity Size of @p out in bytes.
 * @return Number of encoded bytes, or zero on invalid input or insufficient space.
 */
size_t zoo_smb_mqtt_encode_remaining_length(uint32_t value, uint8_t* out, size_t capacity)
{
    size_t count = 0;
    if (!out || capacity == 0 || value > 268435455U)
        return 0;

    do
    {
        if (count >= capacity)
            return 0;
        uint8_t encoded = (uint8_t)(value % 128U);
        value /= 128U;
        if (value > 0)
            encoded |= 0x80U;
        out[count++] = encoded;
    } while (value > 0);

    return count;
}

/**
 * @brief Decode an MQTT remaining-length value from a connected socket.
 * @param[in] socket_fd Connected MQTT socket descriptor.
 * @param[out] value Decoded remaining length.
 * @param[out] bytes_used Number of bytes consumed from the socket.
 * @param[in] timeout_ms Receive timeout in milliseconds.
 * @return ZOO_TRUE on success; ZOO_FALSE on timeout or malformed input.
 */
static ZOO_BOOL mqtt_decode_remaining_length(
    int socket_fd, uint32_t* value, size_t* bytes_used, uint32_t timeout_ms)
{
    uint32_t multiplier = 1;
    uint32_t result = 0;
    size_t count = 0;
    if (!value || !bytes_used)
        return ZOO_FALSE;

    do
    {
        uint8_t encoded = 0;
        struct pollfd pfd = {.fd = socket_fd, .events = POLLIN};
        int ready = poll(&pfd, 1, (int)timeout_ms);
        if (ready <= 0 || !(pfd.revents & POLLIN))
            return ZOO_FALSE;
        ssize_t received = recv(socket_fd, &encoded, 1, 0);
        if (received != 1)
            return ZOO_FALSE;
        result += (uint32_t)(encoded & 0x7FU) * multiplier;
        multiplier *= 128U;
        count++;
        if ((encoded & 0x80U) == 0)
            break;
        if (count == 4)
            return ZOO_FALSE;
    } while (ZOO_TRUE);

    *value = result;
    *bytes_used = count;
    return ZOO_TRUE;
}

/**
 * @brief Receive an exact number of bytes from a socket.
 * @param[in] socket_fd Connected socket descriptor.
 * @param[out] buffer Destination buffer.
 * @param[in] size Number of bytes to receive.
 * @param[in] timeout_ms Total receive timeout in milliseconds.
 * @return ZOO_TRUE when all bytes are received; otherwise ZOO_FALSE.
 */
static ZOO_BOOL mqtt_recv_exact(int socket_fd, uint8_t* buffer, size_t size, uint32_t timeout_ms)
{
    size_t offset = 0;
    uint64_t deadline_ms = mqtt_now_ms() + timeout_ms;

    while (offset < size)
    {
        uint64_t now_ms = mqtt_now_ms();
        int wait_ms = now_ms < deadline_ms ? (int)(deadline_ms - now_ms) : 0;
        struct pollfd pfd = {.fd = socket_fd, .events = POLLIN};
        if (poll(&pfd, 1, wait_ms) <= 0 || !(pfd.revents & POLLIN))
            return ZOO_FALSE;
        ssize_t received = recv(socket_fd, buffer + offset, size - offset, 0);
        if (received <= 0)
            return ZOO_FALSE;
        offset += (size_t)received;
    }
    return ZOO_TRUE;
}

/**
 * @brief Send an entire buffer on the MQTT connection.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] data Bytes to send.
 * @param[in] size Number of bytes to send.
 * @return ZOO_TRUE on complete transmission; otherwise ZOO_FALSE.
 */
static ZOO_BOOL mqtt_send_all(MQTT_TRANSPORT_IMPL* impl, const uint8_t* data, size_t size)
{
    size_t offset = 0;
    while (offset < size)
    {
        struct pollfd pfd = {.fd = impl->socket_fd, .events = POLLOUT};
        if (poll(&pfd, 1, (int)impl->config->timeout_ms) <= 0 || !(pfd.revents & POLLOUT))
            return ZOO_FALSE;
        ssize_t sent = send(impl->socket_fd, data + offset, size - offset, MSG_NOSIGNAL);
        if (sent <= 0)
            return ZOO_FALSE;
        offset += (size_t)sent;
    }
    impl->last_activity_ms = mqtt_now_ms();
    return ZOO_TRUE;
}

/**
 * @brief Append one byte to an MQTT packet body.
 * @param[out] packet Destination packet buffer.
 * @param[in] capacity Buffer capacity in bytes.
 * @param[in,out] offset Current write offset.
 * @param[in] value Byte value to append.
 * @return ZOO_TRUE on success; ZOO_FALSE when the buffer is exhausted.
 */
static ZOO_BOOL mqtt_append_u8(uint8_t* packet, size_t capacity, size_t* offset, uint8_t value)
{
    if (!packet || !offset || *offset >= capacity)
        return ZOO_FALSE;
    packet[(*offset)++] = value;
    return ZOO_TRUE;
}

/**
 * @brief Append a network-order 16-bit value to an MQTT packet body.
 * @param[out] packet Destination packet buffer.
 * @param[in] capacity Buffer capacity in bytes.
 * @param[in,out] offset Current write offset.
 * @param[in] value Value to append.
 * @return ZOO_TRUE on success; ZOO_FALSE when the buffer is exhausted.
 */
static ZOO_BOOL mqtt_append_u16(uint8_t* packet, size_t capacity, size_t* offset, uint16_t value)
{
    return mqtt_append_u8(packet, capacity, offset, (uint8_t)(value >> 8U)) &&
           mqtt_append_u8(packet, capacity, offset, (uint8_t)value);
}

/**
 * @brief Append raw bytes to an MQTT packet body.
 * @param[out] packet Destination packet buffer.
 * @param[in] capacity Buffer capacity in bytes.
 * @param[in,out] offset Current write offset.
 * @param[in] data Source bytes; may be NULL only when @p size is zero.
 * @param[in] size Number of bytes to append.
 * @return ZOO_TRUE on success; ZOO_FALSE on invalid space.
 */
static ZOO_BOOL mqtt_append_bytes(
    uint8_t* packet, size_t capacity, size_t* offset, const void* data, size_t size)
{
    if (!packet || !offset || size > capacity - *offset)
        return ZOO_FALSE;
    if (size > 0 && data)
        memcpy(packet + *offset, data, size);
    *offset += size;
    return ZOO_TRUE;
}

/**
 * @brief Append an MQTT UTF-8 length-prefixed string.
 * @param[out] packet Destination packet buffer.
 * @param[in] capacity Buffer capacity in bytes.
 * @param[in,out] offset Current write offset.
 * @param[in] value Null-terminated string to append.
 * @return ZOO_TRUE on success; ZOO_FALSE when encoding cannot fit.
 */
static ZOO_BOOL mqtt_append_string(
    uint8_t* packet, size_t capacity, size_t* offset, const char* value)
{
    size_t length = value ? strlen(value) : 0;
    return length <= UINT16_MAX &&
           mqtt_append_u16(packet, capacity, offset, (uint16_t)length) &&
           mqtt_append_bytes(packet, capacity, offset, value, length);
}

/**
 * @brief Assemble an MQTT fixed header and body into a complete packet.
 * @param[in] fixed_header MQTT fixed-header byte.
 * @param[in] body Packet variable header and payload.
 * @param[in] body_size Number of body bytes.
 * @param[out] packet Destination packet buffer.
 * @param[in] capacity Destination buffer capacity.
 * @return Complete packet size, or zero when the packet cannot be encoded.
 */
static size_t mqtt_make_packet(
    uint8_t fixed_header, const uint8_t* body, size_t body_size, uint8_t* packet, size_t capacity)
{
    uint8_t encoded_length[4];
    size_t encoded_size = zoo_smb_mqtt_encode_remaining_length(
        (uint32_t)body_size, encoded_length, sizeof(encoded_length));
    if (encoded_size == 0 || body_size > capacity - 1U - encoded_size)
        return 0;

    packet[0] = fixed_header;
    memcpy(packet + 1, encoded_length, encoded_size);
    if (body_size > 0)
        memcpy(packet + 1U + encoded_size, body, body_size);
    return 1U + encoded_size + body_size;
}

/**
 * @brief Convert an SMB topic into the configured MQTT topic.
 * @param[in] impl MQTT transport implementation.
 * @param[in] topic SMB logical topic.
 * @param[out] out Destination topic string.
 * @param[in] capacity Destination capacity.
 */
static void mqtt_format_topic(
    const MQTT_TRANSPORT_IMPL* impl, const char* topic, char* out, size_t capacity)
{
    const char* prefix = impl->config->mqtt.topic_prefix;
    if (prefix[0] == '\0')
        snprintf(out, capacity, "%s", topic);
    else
        snprintf(out, capacity, "%s/%s", prefix, topic);
    out[capacity - 1] = '\0';
}

/**
 * @brief Remove the configured MQTT prefix from an inbound topic.
 * @param[in] impl MQTT transport implementation.
 * @param[in] topic MQTT topic string.
 * @return Pointer to the logical SMB topic within @p topic.
 */
static const char* mqtt_unformat_topic(const MQTT_TRANSPORT_IMPL* impl, const char* topic)
{
    const char* prefix = impl->config->mqtt.topic_prefix;
    size_t prefix_length = strlen(prefix);
    if (prefix_length > 0 && strncmp(topic, prefix, prefix_length) == 0 &&
        topic[prefix_length] == '/')
        return topic + prefix_length + 1U;
    return topic;
}

/**
 * @brief Allocate an unused non-zero MQTT packet identifier.
 * @param[in,out] impl MQTT transport implementation.
 * @return Next packet identifier not present in the pending table.
 */
static uint16_t mqtt_next_packet_id(MQTT_TRANSPORT_IMPL* impl)
{
    do
    {
        impl->next_packet_id++;
        if (impl->next_packet_id == 0)
            impl->next_packet_id = 1;
        ZOO_BOOL in_use = ZOO_FALSE;
        for (size_t i = 0; i < MQTT_MAX_PENDING; ++i)
        {
            if (impl->pending[i].active &&
                impl->pending[i].packet_id == impl->next_packet_id)
            {
                in_use = ZOO_TRUE;
                break;
            }
        }
        if (!in_use)
            break;
    } while (ZOO_TRUE);
    return impl->next_packet_id;
}

/**
 * @brief Store SMB correlation metadata for an MQTT packet awaiting acknowledgment.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] packet_id MQTT packet identifier.
 * @param[in] msg Original SMB message.
 * @return ZOO_TRUE on success; ZOO_FALSE when the pending table is full.
 */
static ZOO_BOOL mqtt_add_pending(
    MQTT_TRANSPORT_IMPL* impl, uint16_t packet_id, const ZOO_SMB_MSG_STRUCT* msg)
{
    for (size_t i = 0; i < MQTT_MAX_PENDING; ++i)
    {
        if (!impl->pending[i].active)
        {
            MQTT_PENDING_STRUCT* pending = &impl->pending[i];
            memset(pending, 0, sizeof(*pending));
            pending->packet_id = packet_id;
            pending->msg_type = (ZOO_SMB_MSG_TYPE_ENUM)msg->header.msg_type;
            pending->msg_id = msg->header.msg_id;
            pending->request_id = msg->header.request_id;
            snprintf(pending->sender, sizeof(pending->sender), "%s", msg->header.sender);
            snprintf(pending->topic, sizeof(pending->topic), "%s", msg->header.topic);
            pending->active = ZOO_TRUE;
            return ZOO_TRUE;
        }
    }
    return ZOO_FALSE;
}

/**
 * @brief Remove and return one pending MQTT correlation record.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] packet_id MQTT packet identifier to find.
 * @param[out] out Removed correlation record.
 * @return ZOO_TRUE when the record exists; otherwise ZOO_FALSE.
 */
static ZOO_BOOL mqtt_take_pending(
    MQTT_TRANSPORT_IMPL* impl, uint16_t packet_id, MQTT_PENDING_STRUCT* out)
{
    for (size_t i = 0; i < MQTT_MAX_PENDING; ++i)
    {
        if (impl->pending[i].active && impl->pending[i].packet_id == packet_id)
        {
            *out = impl->pending[i];
            impl->pending[i].active = ZOO_FALSE;
            return ZOO_TRUE;
        }
    }
    return ZOO_FALSE;
}

/**
 * @brief Notify transport observers without holding the observer-list lock.
 * @param[in] impl MQTT transport implementation.
 * @param[in] message Message delivered to each observer.
 */
static void mqtt_notify_observers(MQTT_TRANSPORT_IMPL* impl, const ZOO_SMB_MSG_STRUCT* message)
{
    TRANSPORT_DATA_OBSERVER_STRUCT observers[MAX_TRANSPORT_DATA_OBSERVER_SIZE];
    size_t count = 0;

    ZOO_MUTEX_LOCK(&impl->transport->data_observers_lock);
    size_t list_size = zoo_list_size(impl->transport->data_observers);
    if (list_size > MAX_TRANSPORT_DATA_OBSERVER_SIZE)
        list_size = MAX_TRANSPORT_DATA_OBSERVER_SIZE;
    for (size_t i = 0; i < list_size; ++i)
    {
        TRANSPORT_DATA_OBSERVER_STRUCT* observer =
            (TRANSPORT_DATA_OBSERVER_STRUCT*)zoo_list_at(impl->transport->data_observers, i);
        if (observer && observer->handler)
            observers[count++] = *observer;
    }
    ZOO_MUTEX_UNLOCK(&impl->transport->data_observers_lock);

    for (size_t i = 0; i < count; ++i)
        observers[i].handler(observers[i].user_data, message);
}

/**
 * @brief Build and send an MQTT 3.1.1 CONNECT packet.
 * @param[in,out] impl MQTT transport implementation.
 * @return ZOO_SMB_OK on success, otherwise a transport error.
 */
static ZOO_ERROR_TYPE mqtt_send_connect(MQTT_TRANSPORT_IMPL* impl)
{
    uint8_t body[512] = {0};
    size_t body_size = 0;
    char client_id[MAX_TRANSPORT_NAME_LENGTH + 32];
    const char* configured_client_id = impl->config->mqtt.client_id;

    snprintf(client_id, sizeof(client_id), "%s",
             configured_client_id[0] != '\0' ? configured_client_id : impl->config->name);
    client_id[sizeof(client_id) - 1] = '\0';

    uint8_t connect_flags = impl->config->mqtt.clean_session ? 0x02U : 0x00U;
    if (impl->config->mqtt.username[0] != '\0')
        connect_flags |= 0x80U;
    if (impl->config->mqtt.password[0] != '\0')
        connect_flags |= 0x40U;

    if (!mqtt_append_string(body, sizeof(body), &body_size, "MQTT") ||
        !mqtt_append_u8(body, sizeof(body), &body_size, MQTT_PROTOCOL_LEVEL) ||
        !mqtt_append_u8(body, sizeof(body), &body_size, connect_flags) ||
        !mqtt_append_u16(body, sizeof(body), &body_size, impl->config->mqtt.keepalive_seconds) ||
        !mqtt_append_string(body, sizeof(body), &body_size, client_id) ||
        ((connect_flags & 0x80U) &&
         !mqtt_append_string(body, sizeof(body), &body_size, impl->config->mqtt.username)) ||
        ((connect_flags & 0x40U) &&
         !mqtt_append_string(body, sizeof(body), &body_size, impl->config->mqtt.password)))
        return ZOO_SMB_ERROR_TRANSPORT_INIT_FAILED;

    uint8_t packet[sizeof(body) + 5U];
    size_t packet_size = mqtt_make_packet(
        MQTT_CONNECT_PACKET_TYPE, body, body_size, packet, sizeof(packet));
    if (packet_size == 0)
        return ZOO_SMB_ERROR_TRANSPORT_INIT_FAILED;

    return mqtt_send_all(impl, packet, packet_size)
               ? ZOO_SMB_OK
               : ZOO_SMB_ERROR_TRANSPORT_CONNECT_FAILED;
}

/**
 * @brief Wait for a successful MQTT CONNACK response.
 * @param[in] impl MQTT transport implementation.
 * @return ZOO_TRUE when the broker accepts the connection; otherwise ZOO_FALSE.
 */
static ZOO_BOOL mqtt_wait_for_connack(MQTT_TRANSPORT_IMPL* impl)
{
    uint8_t fixed_header = 0;
    if (!mqtt_recv_exact(impl->socket_fd, &fixed_header, 1, impl->config->mqtt.connect_timeout_ms))
        return ZOO_FALSE;
    uint32_t remaining = 0;
    size_t ignored = 0;
    if (fixed_header != MQTT_CONNACK_PACKET_TYPE ||
        !mqtt_decode_remaining_length(
            impl->socket_fd, &remaining, &ignored, impl->config->mqtt.connect_timeout_ms) ||
        remaining != 2)
        return ZOO_FALSE;

    uint8_t response[2];
    return mqtt_recv_exact(
               impl->socket_fd, response, sizeof(response), impl->config->mqtt.connect_timeout_ms) &&
           response[1] == 0;
}

/**
 * @brief Allocate, encode, and send one MQTT packet while the send lock is held.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] fixed_header MQTT fixed-header byte.
 * @param[in] body Packet variable header and payload.
 * @param[in] body_size Number of body bytes.
 * @return ZOO_SMB_OK on success, otherwise an allocation or transport error.
 */
static ZOO_ERROR_TYPE mqtt_send_packet_locked(
    MQTT_TRANSPORT_IMPL* impl, uint8_t fixed_header, const uint8_t* body, size_t body_size)
{
    if (body_size > MQTT_MAX_PACKET_SIZE)
        return ZOO_SMB_ERROR_TRANSPORT_MESSAGE_TOO_LARGE;

    size_t capacity = body_size + 6U;
    uint8_t* packet = (uint8_t*)zoo_allocate_from_pool(capacity);
    if (!packet)
        return ZOO_SMB_ERROR_OUT_OF_MEMORY;

    size_t packet_size = mqtt_make_packet(fixed_header, body, body_size, packet, capacity);
    ZOO_ERROR_TYPE result = packet_size > 0 && mqtt_send_all(impl, packet, packet_size)
                                ? ZOO_SMB_OK
                                : ZOO_SMB_ERROR_TRANSPORT_SEND_FAILED;
    zoo_free_to_pool(packet);
    return result;
}

/**
 * @brief Translate an SMB SUB message into MQTT SUBSCRIBE.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] message SMB subscribe message.
 * @return ZOO_SMB_OK on successful transmission, otherwise an error code.
 */
static ZOO_ERROR_TYPE mqtt_send_subscribe_locked(
    MQTT_TRANSPORT_IMPL* impl, const ZOO_SMB_MSG_STRUCT* message)
{
    char topic[256];
    mqtt_format_topic(impl, message->header.topic, topic, sizeof(topic));
    uint8_t qos = impl->config->mqtt.default_qos > 1 ? 1 : impl->config->mqtt.default_qos;
    uint16_t packet_id = mqtt_next_packet_id(impl);
    uint8_t body[384] = {0};
    size_t body_size = 0;
    if (!mqtt_append_u16(body, sizeof(body), &body_size, packet_id) ||
        !mqtt_append_string(body, sizeof(body), &body_size, topic) ||
        !mqtt_append_u8(body, sizeof(body), &body_size, qos))
        return ZOO_SMB_ERROR_TRANSPORT_MESSAGE_TOO_LARGE;

    if (!mqtt_add_pending(impl, packet_id, message))
        return ZOO_SMB_ERROR_QUEUE_FULL;

    ZOO_ERROR_TYPE result =
        mqtt_send_packet_locked(impl, MQTT_SUBSCRIBE_PACKET_TYPE, body, body_size);
    if (ZOO_SMB_IS_SUCCESS(result))
    {
        for (size_t i = 0; i < MQTT_MAX_SUBSCRIPTIONS; ++i)
        {
            if (!impl->subscriptions[i].active)
            {
                snprintf(impl->subscriptions[i].topic, sizeof(impl->subscriptions[i].topic), "%s",
                         message->header.topic);
                impl->subscriptions[i].active = ZOO_TRUE;
                break;
            }
        }
    }
    else
    {
        MQTT_PENDING_STRUCT ignored;
        (void)mqtt_take_pending(impl, packet_id, &ignored);
    }
    return result;
}

/**
 * @brief Translate an SMB UNSUB message into MQTT UNSUBSCRIBE.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] message SMB unsubscribe message.
 * @return ZOO_SMB_OK on successful transmission, otherwise an error code.
 */
static ZOO_ERROR_TYPE mqtt_send_unsubscribe_locked(
    MQTT_TRANSPORT_IMPL* impl, const ZOO_SMB_MSG_STRUCT* message)
{
    char topic[256];
    mqtt_format_topic(impl, message->header.topic, topic, sizeof(topic));
    uint16_t packet_id = mqtt_next_packet_id(impl);
    uint8_t body[384] = {0};
    size_t body_size = 0;
    if (!mqtt_append_u16(body, sizeof(body), &body_size, packet_id) ||
        !mqtt_append_string(body, sizeof(body), &body_size, topic) ||
        !mqtt_add_pending(impl, packet_id, message))
        return ZOO_SMB_ERROR_TRANSPORT_MESSAGE_TOO_LARGE;

    ZOO_ERROR_TYPE result =
        mqtt_send_packet_locked(impl, MQTT_UNSUBSCRIBE_PACKET_TYPE, body, body_size);
    if (ZOO_SMB_IS_SUCCESS(result))
    {
        for (size_t i = 0; i < MQTT_MAX_SUBSCRIPTIONS; ++i)
        {
            if (impl->subscriptions[i].active &&
                strcmp(impl->subscriptions[i].topic, message->header.topic) == 0)
                impl->subscriptions[i].active = ZOO_FALSE;
        }
    }
    else
    {
        MQTT_PENDING_STRUCT ignored;
        (void)mqtt_take_pending(impl, packet_id, &ignored);
    }
    return result;
}

/**
 * @brief Translate an SMB PUB message into MQTT PUBLISH.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] message SMB publication message.
 * @return ZOO_SMB_OK on successful transmission, otherwise an error code.
 */
static ZOO_ERROR_TYPE mqtt_send_publish_locked(
    MQTT_TRANSPORT_IMPL* impl, const ZOO_SMB_MSG_STRUCT* message)
{
    char topic[256];
    mqtt_format_topic(impl, message->header.topic, topic, sizeof(topic));
    uint8_t qos = impl->config->mqtt.default_qos > 1 ? 1 : impl->config->mqtt.default_qos;
    size_t body_capacity = strlen(topic) + message->header.payload_size + 16U;
    uint8_t* body = (uint8_t*)zoo_allocate_from_pool(body_capacity);
    if (!body)
        return ZOO_SMB_ERROR_OUT_OF_MEMORY;

    size_t body_size = 0;
    uint16_t packet_id = 0;
    ZOO_BOOL valid = mqtt_append_string(body, body_capacity, &body_size, topic);
    if (valid && qos > 0)
    {
        packet_id = mqtt_next_packet_id(impl);
        valid = mqtt_append_u16(body, body_capacity, &body_size, packet_id);
    }
    if (valid)
        valid = mqtt_append_bytes(body, body_capacity, &body_size,
                                  message->payload, message->header.payload_size);
    if (!valid)
    {
        zoo_free_to_pool(body);
        return ZOO_SMB_ERROR_TRANSPORT_MESSAGE_TOO_LARGE;
    }
    if (qos > 0 && !mqtt_add_pending(impl, packet_id, message))
    {
        zoo_free_to_pool(body);
        return ZOO_SMB_ERROR_QUEUE_FULL;
    }

    ZOO_ERROR_TYPE result = mqtt_send_packet_locked(
        impl, (uint8_t)(MQTT_PUBLISH_PACKET_TYPE | (qos << 1U)), body, body_size);
    zoo_free_to_pool(body);
    if (!ZOO_SMB_IS_SUCCESS(result) && qos > 0)
    {
        MQTT_PENDING_STRUCT ignored;
        (void)mqtt_take_pending(impl, packet_id, &ignored);
    }
    return result;
}

/**
 * @brief Send an SMB message through the MQTT transport.
 * @param[in] transport_impl MQTT implementation handle.
 * @param[in] message SMB message to translate.
 * @param[in] receiver SMB receiver identifier; unused because MQTT routes by topic.
 * @return ZOO_SMB_OK on success, otherwise an error code.
 */
static ZOO_ERROR_TYPE mqtt_send_message(
    void* transport_impl, const ZOO_SMB_MSG_STRUCT* message, const char* receiver)
{
    ZOO_SMB_UNUSED(receiver);
    if (!transport_impl || !message)
        return ZOO_SMB_ERROR_INVALID_PARAM;

    MQTT_TRANSPORT_IMPL* impl = (MQTT_TRANSPORT_IMPL*)transport_impl;
    if (!atomic_load(&impl->connected) || impl->socket_fd < 0)
        return ZOO_SMB_ERROR_TRANSPORT_CONNECT_FAILED;

    ZOO_MUTEX_LOCK(&impl->mutex);
    ZOO_ERROR_TYPE result = ZOO_SMB_ERROR_NOT_SUPPORTED;
    switch ((ZOO_SMB_MSG_TYPE_ENUM)message->header.msg_type)
    {
        case ZOO_SMB_MSG_TYPE_SUB:
            result = mqtt_send_subscribe_locked(impl, message);
            break;
        case ZOO_SMB_MSG_TYPE_UNSUB:
            result = mqtt_send_unsubscribe_locked(impl, message);
            break;
        case ZOO_SMB_MSG_TYPE_PUB:
            result = mqtt_send_publish_locked(impl, message);
            break;
        case ZOO_SMB_MSG_TYPE_PUBACK:
        case ZOO_SMB_MSG_TYPE_SUBACK:
        case ZOO_SMB_MSG_TYPE_UNSUBACK:
            result = ZOO_SMB_OK;
            break;
        default:
            ZOO_LOG_WARN("MQTT transport does not support SMB message type %u",
                         message->header.msg_type);
            break;
    }
    ZOO_MUTEX_UNLOCK(&impl->mutex);
    return result;
}

/**
 * @brief Emit an SMB acknowledgment for a completed MQTT packet.
 * @param[in] impl MQTT transport implementation.
 * @param[in] ack_type SMB acknowledgment message type.
 * @param[in] pending Original request correlation record.
 * @param[in] accepted ZOO_TRUE when the broker accepted the request.
 */
static void mqtt_emit_ack(
    MQTT_TRANSPORT_IMPL* impl, ZOO_SMB_MSG_TYPE_ENUM ack_type,
    const MQTT_PENDING_STRUCT* pending, ZOO_BOOL accepted)
{
    ZOO_SMB_QOS_NEGOTIATION_RESULT_STRUCT negotiation = {
        .matched = accepted,
        .incompatibility_mask = 0};
    const void* payload = NULL;
    size_t payload_size = 0;
    if (ack_type == ZOO_SMB_MSG_TYPE_SUBACK)
    {
        payload = &negotiation;
        payload_size = sizeof(negotiation);
    }
    ZOO_SMB_MSG_STRUCT* message = zoo_smb_create_message(
        ack_type, "mqtt", pending->topic, payload, payload_size,
        pending->msg_id, pending->request_id);
    if (!message)
    {
        ZOO_LOG_ERROR("Failed to allocate MQTT acknowledgement mapping");
        return;
    }
    mqtt_notify_observers(impl, message);
    zoo_smb_destroy_message(message);
}

/**
 * @brief Handle MQTT PUBACK, SUBACK, or UNSUBACK and notify SMB observers.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] body MQTT acknowledgment body.
 * @param[in] body_size Body length in bytes.
 */
static void mqtt_handle_ack(MQTT_TRANSPORT_IMPL* impl, const uint8_t* body, size_t body_size)
{
    if (body_size < 2)
        return;
    uint16_t packet_id = (uint16_t)(((uint16_t)body[0] << 8U) | body[1]);
    MQTT_PENDING_STRUCT pending;
    ZOO_MUTEX_LOCK(&impl->mutex);
    ZOO_BOOL found = mqtt_take_pending(impl, packet_id, &pending);
    ZOO_MUTEX_UNLOCK(&impl->mutex);
    if (!found)
        return;

    ZOO_SMB_MSG_TYPE_ENUM ack_type = ZOO_SMB_MSG_TYPE_PUBACK;
    ZOO_BOOL accepted = ZOO_TRUE;
    if (pending.msg_type == ZOO_SMB_MSG_TYPE_SUB)
    {
        ack_type = ZOO_SMB_MSG_TYPE_SUBACK;
        accepted = body_size >= 3 && body[2] != 0x80U;
        if (!accepted)
        {
            ZOO_MUTEX_LOCK(&impl->mutex);
            for (size_t i = 0; i < MQTT_MAX_SUBSCRIPTIONS; ++i)
            {
                if (impl->subscriptions[i].active &&
                    strcmp(impl->subscriptions[i].topic, pending.topic) == 0)
                    impl->subscriptions[i].active = ZOO_FALSE;
            }
            ZOO_MUTEX_UNLOCK(&impl->mutex);
        }
    }
    else if (pending.msg_type == ZOO_SMB_MSG_TYPE_UNSUB)
        ack_type = ZOO_SMB_MSG_TYPE_UNSUBACK;
    mqtt_emit_ack(impl, ack_type, &pending, accepted);
}

/**
 * @brief Translate an inbound MQTT PUBLISH message into an SMB PUB message.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] fixed_header MQTT PUBLISH fixed-header byte.
 * @param[in] body MQTT publish variable header and payload.
 * @param[in] body_size Body length in bytes.
 */
static void mqtt_handle_publish(
    MQTT_TRANSPORT_IMPL* impl, uint8_t fixed_header, const uint8_t* body, size_t body_size)
{
    if (body_size < 2)
        return;
    size_t offset = 0;
    size_t topic_length = (size_t)(((size_t)body[offset] << 8U) | body[offset + 1U]);
    offset += 2;
    if (topic_length == 0 || topic_length > body_size - offset)
        return;

    char mqtt_topic[256];
    size_t copy_size = topic_length < sizeof(mqtt_topic) - 1U ? topic_length : sizeof(mqtt_topic) - 1U;
    memcpy(mqtt_topic, body + offset, copy_size);
    mqtt_topic[copy_size] = '\0';
    offset += topic_length;

    uint8_t qos = (uint8_t)((fixed_header >> 1U) & 0x03U);
    uint16_t packet_id = 0;
    if (qos > 0)
    {
        if (body_size - offset < 2)
            return;
        packet_id = (uint16_t)(((uint16_t)body[offset] << 8U) | body[offset + 1U]);
        offset += 2;
    }

    const char* smb_topic = mqtt_unformat_topic(impl, mqtt_topic);
    ZOO_SMB_MSG_STRUCT* message = zoo_smb_create_message(
        ZOO_SMB_MSG_TYPE_PUB, "mqtt", smb_topic,
        body + offset, body_size - offset, 0, 0);
    if (!message)
        return;
    mqtt_notify_observers(impl, message);
    zoo_smb_destroy_message(message);

    if (qos == 1 && packet_id != 0)
    {
        uint8_t ack[2] = {(uint8_t)(packet_id >> 8U), (uint8_t)packet_id};
        ZOO_MUTEX_LOCK(&impl->mutex);
        (void)mqtt_send_packet_locked(impl, MQTT_PUBACK_PACKET_TYPE, ack, sizeof(ack));
        ZOO_MUTEX_UNLOCK(&impl->mutex);
    }
}

/**
 * @brief Read and dispatch one complete MQTT control packet.
 * @param[in,out] impl MQTT transport implementation.
 * @param[in] timeout_ms Receive timeout in milliseconds.
 * @return ZOO_TRUE when a frame is processed; ZOO_FALSE on I/O or protocol failure.
 */
static ZOO_BOOL mqtt_read_frame(MQTT_TRANSPORT_IMPL* impl, uint32_t timeout_ms)
{
    uint8_t fixed_header = 0;
    if (!mqtt_recv_exact(impl->socket_fd, &fixed_header, 1, timeout_ms))
        return ZOO_FALSE;

    uint32_t remaining_size = 0;
    size_t ignored = 0;
    if (!mqtt_decode_remaining_length(
            impl->socket_fd, &remaining_size, &ignored, impl->config->timeout_ms) ||
        remaining_size > MQTT_MAX_PACKET_SIZE)
        return ZOO_FALSE;

    uint8_t* body = NULL;
    if (remaining_size > 0)
    {
        body = (uint8_t*)zoo_allocate_from_pool(remaining_size);
        if (!body || !mqtt_recv_exact(
                         impl->socket_fd, body, remaining_size, impl->config->timeout_ms))
        {
            if (body)
                zoo_free_to_pool(body);
            return ZOO_FALSE;
        }
    }

    uint8_t packet_type = (uint8_t)(fixed_header & 0xF0U);
    if (packet_type == MQTT_PUBLISH_PACKET_TYPE)
        mqtt_handle_publish(impl, fixed_header, body, remaining_size);
    else if (packet_type == MQTT_PUBACK_PACKET_TYPE ||
             packet_type == MQTT_SUBACK_PACKET_TYPE ||
             packet_type == MQTT_UNSUBACK_PACKET_TYPE)
        mqtt_handle_ack(impl, body, remaining_size);

    if (body)
        zoo_free_to_pool(body);
    impl->last_activity_ms = mqtt_now_ms();
    return ZOO_TRUE;
}

/**
 * @brief Resolve and connect to the configured MQTT broker and await CONNACK.
 * @param[in,out] impl MQTT transport implementation.
 * @return ZOO_SMB_OK on a successful broker session, otherwise an error code.
 */
static ZOO_ERROR_TYPE mqtt_connect(MQTT_TRANSPORT_IMPL* impl)
{
    char port[8];
    snprintf(port, sizeof(port), "%u", impl->config->mqtt.broker_port);

    struct addrinfo hints;
    struct addrinfo* addresses = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(impl->config->mqtt.broker_address, port, &hints, &addresses) != 0 ||
        !addresses)
        return ZOO_SMB_ERROR_SOCKET_CONNECT_FAILED;

    ZOO_ERROR_TYPE result = ZOO_SMB_ERROR_SOCKET_CONNECT_FAILED;
    for (struct addrinfo* address = addresses; address; address = address->ai_next)
    {
        int socket_fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (socket_fd < 0)
            continue;
        int flags = fcntl(socket_fd, F_GETFL, 0);
        if (flags >= 0)
            (void)fcntl(socket_fd, F_SETFL, flags | O_NONBLOCK);

        int connect_result = connect(socket_fd, address->ai_addr, (socklen_t)address->ai_addrlen);
        if (connect_result < 0 && errno != EINPROGRESS && errno != EALREADY)
        {
            close(socket_fd);
            continue;
        }

        struct pollfd pfd = {.fd = socket_fd, .events = POLLOUT};
        int ready = poll(&pfd, 1, (int)impl->config->mqtt.connect_timeout_ms);
        int socket_error = 0;
        socklen_t socket_error_size = sizeof(socket_error);
        if (ready <= 0 || getsockopt(socket_fd, SOL_SOCKET, SO_ERROR,
                                     &socket_error, &socket_error_size) != 0 || socket_error != 0)
        {
            close(socket_fd);
            continue;
        }

        flags = fcntl(socket_fd, F_GETFL, 0);
        if (flags >= 0)
            (void)fcntl(socket_fd, F_SETFL, flags & ~O_NONBLOCK);
        impl->socket_fd = socket_fd;
        result = mqtt_send_connect(impl);
        if (ZOO_SMB_IS_SUCCESS(result) && mqtt_wait_for_connack(impl))
            break;
        close(socket_fd);
        impl->socket_fd = -1;
        result = ZOO_SMB_ERROR_TRANSPORT_CONNECT_FAILED;
    }
    freeaddrinfo(addresses);
    return result;
}

/**
 * @brief Resubscribe all active SMB topics after reconnect.
 * @param[in,out] impl MQTT transport implementation.
 */
static void mqtt_replay_subscriptions(MQTT_TRANSPORT_IMPL* impl)
{
    ZOO_MUTEX_LOCK(&impl->mutex);
    for (size_t i = 0; i < MQTT_MAX_SUBSCRIPTIONS; ++i)
    {
        if (!impl->subscriptions[i].active)
            continue;
        char mqtt_topic[256];
        mqtt_format_topic(impl, impl->subscriptions[i].topic, mqtt_topic, sizeof(mqtt_topic));
        uint8_t body[384] = {0};
        size_t body_size = 0;
        uint16_t packet_id = mqtt_next_packet_id(impl);
        uint8_t qos = impl->config->mqtt.default_qos > 1 ? 1 : impl->config->mqtt.default_qos;
        if (mqtt_append_u16(body, sizeof(body), &body_size, packet_id) &&
            mqtt_append_string(body, sizeof(body), &body_size, mqtt_topic) &&
            mqtt_append_u8(body, sizeof(body), &body_size, qos))
            (void)mqtt_send_packet_locked(
                impl, MQTT_SUBSCRIBE_PACKET_TYPE, body, body_size);
    }
    ZOO_MUTEX_UNLOCK(&impl->mutex);
}

/**
 * @brief Run the MQTT connection, receive, keepalive, and reconnect loop.
 * @param[in] transport_impl MQTT implementation handle.
 * @return ZOO_SMB_OK after a clean stop, otherwise an error code.
 */
static ZOO_ERROR_TYPE mqtt_start(void* transport_impl)
{
    MQTT_TRANSPORT_IMPL* impl = (MQTT_TRANSPORT_IMPL*)transport_impl;
    if (!impl)
        return ZOO_SMB_ERROR_INVALID_PARAM;
    if (atomic_exchange(&impl->running, ZOO_TRUE))
        return ZOO_SMB_OK;
    atomic_store(&impl->exited, ZOO_FALSE);

    impl->transport->connection_state = TRANSPORT_CONN_STATE_CONNECTING;
    while (atomic_load(&impl->running))
    {
        if (!ZOO_SMB_IS_SUCCESS(mqtt_connect(impl)))
        {
            impl->transport->connection_state = TRANSPORT_CONN_STATE_RECONNECTING;
            ZOO_SMB_SLEEP_MS(impl->config->mqtt.reconnect_interval_ms);
            continue;
        }

        atomic_store(&impl->connected, ZOO_TRUE);
        impl->transport->connection_state = TRANSPORT_CONN_STATE_CONNECTED;
        impl->last_activity_ms = mqtt_now_ms();
        mqtt_replay_subscriptions(impl);

        while (atomic_load(&impl->running) && atomic_load(&impl->connected))
        {
            struct pollfd pfd = {.fd = impl->socket_fd, .events = POLLIN};
            int ready = poll(&pfd, 1, MQTT_RECEIVE_POLL_MS);
            if (ready > 0)
            {
                if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 ||
                    !mqtt_read_frame(impl, impl->config->timeout_ms))
                {
                    atomic_store(&impl->connected, ZOO_FALSE);
                    break;
                }
            }

            uint64_t keepalive_ms = (uint64_t)impl->config->mqtt.keepalive_seconds * 1000U;
            if (keepalive_ms > 0 && mqtt_now_ms() - impl->last_activity_ms >= keepalive_ms)
            {
                const uint8_t pingreq[] = {MQTT_PINGREQ_PACKET_TYPE, 0};
                ZOO_MUTEX_LOCK(&impl->mutex);
                if (!mqtt_send_all(impl, pingreq, sizeof(pingreq)))
                    atomic_store(&impl->connected, ZOO_FALSE);
                ZOO_MUTEX_UNLOCK(&impl->mutex);
            }
        }

        if (impl->socket_fd >= 0)
        {
            close(impl->socket_fd);
            impl->socket_fd = -1;
        }
        impl->transport->connection_state = TRANSPORT_CONN_STATE_RECONNECTING;
    }

    atomic_store(&impl->connected, ZOO_FALSE);
    impl->transport->connection_state = TRANSPORT_CONN_STATE_DISCONNECTED;
    atomic_store(&impl->exited, ZOO_TRUE);
    return ZOO_SMB_OK;
}

/**
 * @brief Request shutdown of the MQTT event loop.
 * @param[in] transport_impl MQTT implementation handle.
 * @return ZOO_SMB_OK on success; ZOO_SMB_ERROR_INVALID_PARAM for NULL input.
 */
static ZOO_ERROR_TYPE mqtt_stop(void* transport_impl)
{
    MQTT_TRANSPORT_IMPL* impl = (MQTT_TRANSPORT_IMPL*)transport_impl;
    if (!impl)
        return ZOO_SMB_ERROR_INVALID_PARAM;
    atomic_store(&impl->running, ZOO_FALSE);
    atomic_store(&impl->connected, ZOO_FALSE);
    if (impl->socket_fd >= 0)
        shutdown(impl->socket_fd, SHUT_RDWR);
    return ZOO_SMB_OK;
}

/**
 * @brief Check whether MQTT is running with an accepted broker connection.
 * @param[in] transport_impl MQTT implementation handle.
 * @return ZOO_TRUE only when the event loop is running and connected.
 */
static ZOO_BOOL mqtt_is_started(void* transport_impl)
{
    MQTT_TRANSPORT_IMPL* impl = (MQTT_TRANSPORT_IMPL*)transport_impl;
    return impl && atomic_load(&impl->running) && atomic_load(&impl->connected);
}

/**
 * @brief Initialize the private MQTT transport implementation.
 * @param[in,out] transport SMB transport object receiving the implementation handle.
 * @return ZOO_SMB_OK on success, otherwise an error code.
 */
static ZOO_ERROR_TYPE mqtt_init(ZOO_SMB_TRANSPORT_STRUCT* transport)
{
    if (!transport || !transport->config)
        return ZOO_SMB_ERROR_INVALID_PARAM;
    if (!transport->config->mqtt.enabled)
    {
        ZOO_LOG_ERROR("MQTT transport is compiled but disabled in configuration");
        return ZOO_SMB_ERROR_NOT_SUPPORTED;
    }
    if (transport->config->is_server)
    {
        ZOO_LOG_ERROR("MQTT transport supports client nodes only");
        return ZOO_SMB_ERROR_NOT_SUPPORTED;
    }
    if (transport->config->mqtt.broker_address[0] == '\0' ||
        transport->config->mqtt.broker_port == 0 ||
        transport->config->mqtt.default_qos > 1)
        return ZOO_SMB_ERROR_INVALID_PARAM;

    MQTT_TRANSPORT_IMPL* impl =
        (MQTT_TRANSPORT_IMPL*)zoo_allocate_from_pool(sizeof(MQTT_TRANSPORT_IMPL));
    if (!impl)
        return ZOO_SMB_ERROR_OUT_OF_MEMORY;
    memset(impl, 0, sizeof(*impl));
    if (!ZOO_MUTEX_INIT(&impl->mutex))
    {
        zoo_free_to_pool(impl);
        return ZOO_SMB_ERROR_TRANSPORT_INIT_FAILED;
    }
    impl->transport = transport;
    impl->config = transport->config;
    impl->socket_fd = -1;
    impl->next_packet_id = 0;
    atomic_init(&impl->running, ZOO_FALSE);
    atomic_init(&impl->connected, ZOO_FALSE);
    atomic_init(&impl->exited, ZOO_TRUE);
    transport->impl = impl;
    return ZOO_SMB_OK;
}

/**
 * @brief Stop and release the MQTT transport implementation.
 * @param[in] transport_impl MQTT implementation handle.
 */
static void mqtt_destroy(void* transport_impl)
{
    MQTT_TRANSPORT_IMPL* impl = (MQTT_TRANSPORT_IMPL*)transport_impl;
    if (!impl)
        return;
    (void)mqtt_stop(impl);
    for (uint32_t i = 0; i < 500 && !atomic_load(&impl->exited); ++i)
        ZOO_SMB_SLEEP_MS(10);
    if (!atomic_load(&impl->exited))
    {
        ZOO_LOG_WARN("MQTT event loop did not exit before destroy");
        return;
    }
    ZOO_MUTEX_DESTROY(&impl->mutex);
    zoo_free_to_pool(impl);
}

/**
 * @brief Register the MQTT 3.1.1 transport operation table.
 */
void zoo_smb_transport_mqtt_init(void)
{
    static ZOO_SMB_TRANSPORT_OPS_STRUCT mqtt_ops = {
        .init = mqtt_init,
        .destroy = mqtt_destroy,
        .start = mqtt_start,
        .stop = mqtt_stop,
        .send = mqtt_send_message,
        .is_started = mqtt_is_started};
    zoo_smb_transport_register(ZOO_SMB_TRANSPORT_TYPE_MQTT, &mqtt_ops);
    ZOO_LOG_INFO("MQTT 3.1.1 transport module registered");
}
