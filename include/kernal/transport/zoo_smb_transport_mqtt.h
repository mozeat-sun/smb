#ifndef ZOO_SMB_TRANSPORT_MQTT_H
#define ZOO_SMB_TRANSPORT_MQTT_H

#ifdef __cplusplus
extern "C"
{
#endif

#include <stddef.h>
#include <stdint.h>

void zoo_smb_transport_mqtt_init(void);

/**
 * @brief Encode one MQTT remaining-length integer.
 *
 * Exposed for protocol conformance tests and embedders that need to inspect the
 * wire format. It does not allocate memory.
 */
size_t zoo_smb_mqtt_encode_remaining_length(uint32_t value, uint8_t* out, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
