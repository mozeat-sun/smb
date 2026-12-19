#include "unity.h"
#include "zoo_memory_pool.h"
#include "zoo_smb_transport.h"
#include "zoo_smb_transport_mqtt.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct
{
    int listen_fd;
    atomic_bool running;
    atomic_int subscribe_count;
    atomic_int publish_count;
} MOCK_BROKER_STRUCT;

static atomic_int g_suback_count;
static atomic_int g_puback_count;

static size_t mock_decode_length(const uint8_t* packet, size_t capacity, size_t* bytes_used)
{
    size_t value = 0;
    size_t multiplier = 1;
    size_t count = 0;
    do
    {
        TEST_ASSERT_LESS_THAN_UINT32(capacity, count);
        uint8_t encoded = packet[count++];
        value += (size_t)(encoded & 0x7FU) * multiplier;
        multiplier *= 128U;
        if ((encoded & 0x80U) == 0)
            break;
    } while (count < 4);
    *bytes_used = count;
    return value;
}

static int mock_recv_exact(int fd, uint8_t* data, size_t size)
{
    size_t offset = 0;
    while (offset < size)
    {
        ssize_t received = recv(fd, data + offset, size - offset, 0);
        if (received <= 0)
            return -1;
        offset += (size_t)received;
    }
    return 0;
}

static size_t mock_recv_packet(int fd, uint8_t* packet, size_t capacity)
{
    uint8_t header = 0;
    if (mock_recv_exact(fd, &header, 1) != 0)
        return 0;
    packet[0] = header;
    size_t length_bytes = 0;
    size_t remaining = 0;
    size_t offset = 1;
    for (;;)
    {
        uint8_t encoded = 0;
        if (mock_recv_exact(fd, &encoded, 1) != 0 || offset >= capacity)
            return 0;
        packet[offset++] = encoded;
        remaining += (size_t)(encoded & 0x7FU) * (1U << (7U * length_bytes));
        length_bytes++;
        if ((encoded & 0x80U) == 0)
            break;
        if (length_bytes == 4)
            return 0;
    }
    if (remaining > capacity - offset ||
        (remaining > 0 && mock_recv_exact(fd, packet + offset, remaining) != 0))
        return 0;
    return offset + remaining;
}

static void mock_send_packet(int fd, uint8_t type, const uint8_t* body, size_t body_size)
{
    uint8_t packet[32];
    uint8_t length[4];
    size_t length_size = zoo_smb_mqtt_encode_remaining_length(
        (uint32_t)body_size, length, sizeof(length));
    TEST_ASSERT_NOT_EQUAL_UINT32(0, (uint32_t)length_size);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(sizeof(packet), 1U + length_size + body_size);
    packet[0] = type;
    memcpy(packet + 1, length, length_size);
    if (body_size > 0)
        memcpy(packet + 1 + length_size, body, body_size);
    TEST_ASSERT_EQUAL_INT(1U + length_size + body_size,
                           (size_t)send(fd, packet, 1 + length_size + body_size, 0));
}

static void* mock_broker_thread(void* user_data)
{
    MOCK_BROKER_STRUCT* broker = (MOCK_BROKER_STRUCT*)user_data;
    int client_fd = accept(broker->listen_fd, NULL, NULL);
    if (client_fd < 0)
        return NULL;

    uint8_t packet[1024];
    size_t packet_size = mock_recv_packet(client_fd, packet, sizeof(packet));
    if (packet_size == 0 || (packet[0] & 0xF0U) != 0x10)
        goto cleanup;

    const uint8_t connack[] = {0x00, 0x00};
    mock_send_packet(client_fd, 0x20, connack, sizeof(connack));

    while (atomic_load(&broker->running))
    {
        packet_size = mock_recv_packet(client_fd, packet, sizeof(packet));
        if (packet_size == 0)
            break;

        size_t length_bytes = 0;
        (void)mock_decode_length(packet + 1, packet_size - 1, &length_bytes);
        const uint8_t* body = packet + 1 + length_bytes;
        uint8_t type = packet[0] & 0xF0U;
        if (type == 0x80U)
        {
            atomic_fetch_add(&broker->subscribe_count, 1);
            const uint8_t suback[] = {body[0], body[1], 0x01};
            mock_send_packet(client_fd, 0x90, suback, sizeof(suback));
        }
        else if (type == 0x30U && (packet[0] & 0x06U) == 0x02U)
        {
            atomic_fetch_add(&broker->publish_count, 1);
            size_t topic_length = (size_t)(((size_t)body[0] << 8U) | body[1]);
            const uint8_t puback[] = {
                body[2U + topic_length],
                body[3U + topic_length]};
            mock_send_packet(client_fd, 0x40, puback, sizeof(puback));
        }
        else if (type == 0xC0U)
        {
            mock_send_packet(client_fd, 0xD0, NULL, 0);
        }
    }

cleanup:
    close(client_fd);
    return NULL;
}

static void* transport_thread(void* user_data)
{
    (void)zoo_smb_transport_start((ZOO_SMB_TRANSPORT_HANDLE)user_data, ZOO_FALSE);
    return NULL;
}

static void mqtt_observer(void* user_data, const ZOO_SMB_MSG_STRUCT* message)
{
    (void)user_data;
    if (message->header.msg_type == ZOO_SMB_MSG_TYPE_SUBACK)
        atomic_fetch_add(&g_suback_count, 1);
    else if (message->header.msg_type == ZOO_SMB_MSG_TYPE_PUBACK)
        atomic_fetch_add(&g_puback_count, 1);
}

static void wait_for(ZOO_BOOL (*predicate)(void), const char* failure)
{
    for (uint32_t i = 0; i < 200 && !predicate(); ++i)
        usleep(10000);
    TEST_ASSERT_TRUE_MESSAGE(predicate(), failure);
}

static ZOO_SMB_TRANSPORT_HANDLE g_transport;

static ZOO_BOOL transport_connected(void)
{
    return zoo_smb_transport_is_started(g_transport);
}

static ZOO_BOOL suback_received(void)
{
    return atomic_load(&g_suback_count) == 1;
}

static ZOO_BOOL puback_received(void)
{
    return atomic_load(&g_puback_count) == 1;
}

void setUp(void)
{
    atomic_store(&g_suback_count, 0);
    atomic_store(&g_puback_count, 0);
}

void tearDown(void)
{
}

void test_mqtt_remaining_length_encoding(void)
{
    uint8_t encoded[4] = {0};
    TEST_ASSERT_EQUAL_UINT32(1, zoo_smb_mqtt_encode_remaining_length(0, encoded, sizeof(encoded)));
    TEST_ASSERT_EQUAL_HEX8(0x00, encoded[0]);
    TEST_ASSERT_EQUAL_UINT32(2, zoo_smb_mqtt_encode_remaining_length(321, encoded, sizeof(encoded)));
    TEST_ASSERT_EQUAL_HEX8(0xC1, encoded[0]);
    TEST_ASSERT_EQUAL_HEX8(0x02, encoded[1]);
    TEST_ASSERT_EQUAL_UINT32(0, zoo_smb_mqtt_encode_remaining_length(0, encoded, 0));
}

void test_mqtt_transport_qos1_flow(void)
{
    TEST_ASSERT_EQUAL_INT(ZOO_SMB_OK, zoo_create_memory_pool(4 * 1024 * 1024));

    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, listen_fd);
    int reuse = 1;
    TEST_ASSERT_EQUAL_INT(0, setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)));
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    TEST_ASSERT_EQUAL_INT(1, inet_pton(AF_INET, "127.0.0.1", &address.sin_addr));
    address.sin_port = 0;
    TEST_ASSERT_EQUAL_INT(0, bind(listen_fd, (struct sockaddr*)&address, sizeof(address)));
    TEST_ASSERT_EQUAL_INT(0, listen(listen_fd, 1));
    socklen_t address_length = sizeof(address);
    TEST_ASSERT_EQUAL_INT(0, getsockname(listen_fd, (struct sockaddr*)&address, &address_length));

    MOCK_BROKER_STRUCT broker;
    memset(&broker, 0, sizeof(broker));
    broker.listen_fd = listen_fd;
    atomic_init(&broker.running, ZOO_TRUE);
    pthread_t broker_thread_id;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&broker_thread_id, NULL, mock_broker_thread, &broker));

    ZOO_SMB_TRANSPORT_CONFIG_STRUCT config;
    memset(&config, 0, sizeof(config));
    config.type = ZOO_SMB_TRANSPORT_TYPE_MQTT;
    snprintf(config.name, sizeof(config.name), "mqtt-unit");
    snprintf(config.address, sizeof(config.address), "127.0.0.1");
    config.port = ntohs(address.sin_port);
    config.timeout_ms = 500;
    config.retry_interval_s = 1;
    config.mqtt.enabled = ZOO_TRUE;
    snprintf(config.mqtt.broker_address, sizeof(config.mqtt.broker_address), "127.0.0.1");
    config.mqtt.broker_port = ntohs(address.sin_port);
    config.mqtt.keepalive_seconds = 30;
    config.mqtt.reconnect_interval_ms = 50;
    config.mqtt.connect_timeout_ms = 500;
    config.mqtt.default_qos = 1;
    config.mqtt.clean_session = ZOO_TRUE;
    snprintf(config.mqtt.topic_prefix, sizeof(config.mqtt.topic_prefix), "smb");

    g_transport = zoo_smb_create_transport(&config);
    TEST_ASSERT_NOT_NULL(g_transport);
    TRANSPORT_DATA_OBSERVER_STRUCT observer = {.handler = mqtt_observer, .user_data = NULL};
    TEST_ASSERT_EQUAL_INT(ZOO_SMB_OK, zoo_smb_transport_add_data_observer(g_transport, &observer));

    pthread_t transport_thread_id;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&transport_thread_id, NULL, transport_thread, g_transport));
    wait_for(transport_connected, "MQTT transport did not connect");

    ZOO_SMB_MSG_STRUCT* subscribe = zoo_smb_create_message(
        ZOO_SMB_MSG_TYPE_SUB, "unit", "sensor", NULL, 0, 42, 1001);
    TEST_ASSERT_NOT_NULL(subscribe);
    TEST_ASSERT_EQUAL_INT(ZOO_SMB_OK, zoo_smb_transport_send(g_transport, subscribe, NULL));
    wait_for(suback_received, "MQTT SUBACK was not mapped");
    zoo_smb_destroy_message(subscribe);

    const uint8_t payload[] = {0x11, 0x22, 0x33};
    ZOO_SMB_MSG_STRUCT* publish = zoo_smb_create_message(
        ZOO_SMB_MSG_TYPE_PUB, "unit", "sensor", payload, sizeof(payload), 43, 1002);
    TEST_ASSERT_NOT_NULL(publish);
    TEST_ASSERT_EQUAL_INT(ZOO_SMB_OK, zoo_smb_transport_send(g_transport, publish, NULL));
    wait_for(puback_received, "MQTT PUBACK was not mapped");
    zoo_smb_destroy_message(publish);

    TEST_ASSERT_EQUAL_INT(1, atomic_load(&broker.subscribe_count));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&broker.publish_count));
    (void)zoo_smb_transport_stop(g_transport);
    atomic_store(&broker.running, ZOO_FALSE);
    (void)pthread_join(transport_thread_id, NULL);
    (void)pthread_join(broker_thread_id, NULL);
    close(listen_fd);
    zoo_smb_destroy_transport(g_transport);
    g_transport = NULL;
    zoo_destroy_memory_pool();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_mqtt_remaining_length_encoding);
    RUN_TEST(test_mqtt_transport_qos1_flow);
    return UNITY_END();
}
