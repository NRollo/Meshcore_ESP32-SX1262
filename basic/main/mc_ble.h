#pragma once

#include "mc_defs.h"

/* BLE transport for the MeshCore companion protocol: the Nordic UART service used by the phone app.
 * One companion protocol frame per GATT write / notification. */

bool   mc_ble_start(const char *device_name, uint32_t pin);   /* pin 0 = no pairing PIN (just works) */
bool   mc_ble_is_connected(void);                              /* secure link with notifications enabled */
bool   mc_ble_peer_name(char *dest, size_t size);              /* the phone's own name, if it told us (GAP Device Name) */
size_t mc_ble_write_frame(const uint8_t *src, size_t len);     /* queue a frame for the phone */
size_t mc_ble_check_recv_frame(uint8_t dest[MC_MAX_FRAME_SIZE]); /* pumps the send queue; returns a received frame length or 0 */
bool   mc_ble_is_write_busy(void);
void   mc_ble_disable(void);
