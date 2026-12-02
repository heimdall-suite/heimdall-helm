#ifndef HELM_UBX_H
#define HELM_UBX_H

#include <stdbool.h>
#include <stdint.h>

/* u-blox's binary protocol, as much as `gps setup` needs: building frames
   (CFG-VALSET, polls) and reading replies (ACK, MON-VER) out of the same
   byte stream as NMEA. No hardware here, so it's tested on the PC.

   Frame: B5 62, class, id, length (u16 LE), payload, two checksum bytes
   (8-bit Fletcher over class to the end of the payload). Message IDs and
   configuration keys: u-blox's interface description for protocol 32
   (NEO-M9N), checked against ArduPilot's AP_GPS_UBLOX. */

#define UBX_SYNC1 0xB5U
#define UBX_SYNC2 0x62U
#define UBX_OVERHEAD 8U /* sync (2), class, id, length (2), checksum (2) */

#define UBX_CLASS_ACK 0x05U
#define UBX_ID_ACK_NAK 0x00U
#define UBX_ID_ACK_ACK 0x01U
#define UBX_CLASS_CFG 0x06U
#define UBX_ID_CFG_VALSET 0x8AU
#define UBX_CLASS_MON 0x0AU
#define UBX_ID_MON_VER 0x04U

/* CFG-VALSET layers: where a value is written. */
#define UBX_LAYER_RAM 0x01U
#define UBX_LAYER_BBR 0x02U   /* battery-backed RAM */
#define UBX_LAYER_FLASH 0x04U

/* Configuration keys. Bits 30-28 of a key give its value's size. */
#define UBX_KEY_RATE_MEAS 0x30210001UL       /* U2, ms between measurements */
#define UBX_KEY_NAVSPG_DYNMODEL 0x20110021UL /* E1, 5 = sea */
#define UBX_KEY_NMEA_GGA_UART1 0x209100BBUL  /* U1, output every n-th solution, 0 = off */
#define UBX_KEY_NMEA_RMC_UART1 0x209100ACUL
#define UBX_KEY_NMEA_GSV_UART1 0x209100C5UL
#define UBX_KEY_NMEA_GSA_UART1 0x209100C0UL
#define UBX_KEY_NMEA_GLL_UART1 0x209100CAUL
#define UBX_KEY_NMEA_VTG_UART1 0x209100B1UL
#define UBX_DYNMODEL_SEA 5U

typedef struct {
    uint32_t key;
    uint32_t value;
} UbxKeyValue;

/* Builds a frame into `out`. Returns its length, or 0 if it doesn't fit. */
uint16_t ubx_frame(uint8_t cls, uint8_t id, uint8_t const *payload, uint16_t len, uint8_t *out, uint16_t outSize);

/* Builds a CFG-VALSET frame (version 0) for these keys and layers. Each
   value takes the size its key states. Returns the frame's length, or 0 if
   it doesn't fit or a key has a size this doesn't write (8 bytes). */
uint16_t ubx_valset(uint8_t layers, UbxKeyValue const *kv, uint8_t count, uint8_t *out, uint16_t outSize);

/* Longest payload kept: MON-VER is 40 bytes plus 30 per extension line. A
   longer frame is read to its end and dropped. */
#define UBX_MAX_PAYLOAD 400U

typedef struct {
    uint8_t state;
    uint8_t cls;
    uint8_t id;
    uint16_t len;
    uint16_t pos;
    uint8_t ckA;
    uint8_t ckB;
    uint8_t payload[UBX_MAX_PAYLOAD];
} UbxParser;

void ubx_parser_reset(UbxParser *p);

/* True from a B5 until the frame ends: every byte belongs to the frame,
   even one that looks like NMEA's '$'. */
bool ubx_parser_busy(UbxParser const *p);

/* Takes one byte. True when it completes a frame with a good checksum
   that fit: then cls, id, len and payload hold it. */
bool ubx_parser_feed(UbxParser *p, uint8_t b);

#endif /* HELM_UBX_H */
