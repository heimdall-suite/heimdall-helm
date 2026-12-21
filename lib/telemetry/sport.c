#include "sport.h"

#include "board_features.h"

/* Empty on a board without a board_sport_uart_* transport (board.h). */
#if HELM_HAS_SPORT_UART

#include <stdbool.h>
#include "FreeRTOS.h"
#include "task.h"
#include "task_priorities.h"
#include "board.h"
#include "telemetry.h"
#include "params.h"
#if HELM_FEATURE_RADIO_CFG
#include "radio_cfg.h"
#endif

/* Physical ID Helm answers polls on: 0x1B, one of the IDs Betaflight
   reserves for a flight controller (FSSP_SENSOR_ID1). Works with the
   receiver on this wiring (aoa-boat-controller tried four; all did). */
#define SPORT_PHYSICAL_ID 0x1B

/* Physical ID a Lua sportTelemetryPush() arrives on: 0x0D, Betaflight's
   FSSP_SENSOR_ID2. The receiver polls it whether or not a sensor
   answers, which is what a push rides on. */
#define SPORT_PUSH_PHYSICAL_ID 0x0D

/* The radio config protocol (#76): a request chunk arrives as a push
   with this frame ID, Helm's own, its 6 data bytes the chunk. A reply
   chunk goes out in place of a telemetry value when the receiver polls
   SPORT_PHYSICAL_ID, with frame ID 0x32: the only one besides data
   frames that EdgeTX hands sportTelemetryPop(). */
#define SPORT_RADIO_CFG_REQUEST_FRAME_ID 0x60
#define SPORT_RADIO_CFG_REPLY_FRAME_ID 0x32
#define SPORT_RADIO_CFG_CHUNK 6U

/* Heartbeat (uptime). DIY range 0x5100-0x52FF; staying out of EdgeTX's
   DIY_STREAM range (0x5000-0x50FF), which feeds a shared Lua queue. */
#define SPORT_TEST_DATA_ID 0x5100

/* Baro temperature on FrSky's native T1, which a radio shows without Lua.
   Pressure has no native ID (FrSky sends altitude), so it's whole Pa on a
   DIY ID: 0x5106, as aoa-boat-controller sent it, because a radio set up
   for that firmware reads 0x5101 as mode and target (#63). */
#define SPORT_BARO_TEMPERATURE_DATA_ID 0x0400
#define SPORT_BARO_PRESSURE_DATA_ID 0x5106

/* Pitch mode and target, packed as aoa-boat-controller does (#63): mode in
   the high 16 bits (0 OFF, 1 LIMIT, 2 ACTIVE), (int16)(target * 100) in the
   low: degrees in LIMIT/ACTIVE, percent of slider travel in OFF. Keep
   0x5102-0x5104 and 0x5107 free: that radio setup reads its own meaning
   into them. */
#define SPORT_AOA_MODE_TARGET_DATA_ID 0x5101

/* The blackbox (#43): flash use in percent on 0x5105, plain 0-100, as
   aoa-boat-controller sent it, so its radio setup shows it. Log state
   (TelemetryLogState: 0 off, 1 recording, 2 fault) on 0x5108, the next
   DIY ID neither firmware uses. */
#define SPORT_LOG_FLASH_USED_DATA_ID 0x5105
#define SPORT_LOG_STATE_DATA_ID 0x5108
/* The compass heading (#182), centidegrees magnetic, unpacked: AoA's ID
   and format for it, kept for it in #63, so a radio set up for AoA reads
   it as before. Not FrSky's native 0x0840 (Hdg): that's GPS course. */
#define SPORT_MAG_HEADING_DATA_ID 0x5107
/* CRSF carries the same IDs in Helm's own frame (crsf_telemetry.h). */

/* Native FrSky IDs (#41), as Betaflight's telemetry/smartport.c uses them,
   so a radio labels and scales them without Lua. */
#define SPORT_VFAS_DATA_ID 0x0210     /* FSSP_DATAID_VFAS -- pack voltage, 0.01V units */
#define SPORT_CURRENT_DATA_ID 0x0200  /* FSSP_DATAID_CURRENT -- pack current, 0.1A units */
#define SPORT_LATLONG_DATA_ID 0x0800  /* FSSP_DATAID_LATLONG -- same ID sent twice per full
                                          fix, once for latitude and once for longitude, see
                                          sport_encode_gps_coord()'s own comment */
#define SPORT_GPS_ALT_DATA_ID 0x0820  /* FSSP_DATAID_GPS_ALT -- centimeters */
#define SPORT_SPEED_DATA_ID 0x0830    /* FSSP_DATAID_SPEED -- knots * 1000 */
/* FSSP_DATAID_GPS_TIME_DATE: EdgeTX's "Date" sensor. Two values on the
   one ID, as FrSky's GPS sends them: date (yy, month, day, low byte non-
   zero) and time (hh, min, sec, low byte 0). EdgeTX takes the year as
   2000 + yy, and with "Adjust RTC" on sets the radio's clock when a time
   arrives, using the date before it: so date goes first in sport_fields.
   EdgeTX telemetry_sensors.cpp, UNIT_DATETIME. */
#define SPORT_GPS_TIME_DATE_DATA_ID 0x0850

/* T2 ("Tmp2" on the radio). S.Port has no ID for satellites. Plain
   count; AoA packed fix and quality into the same ID, but no radio script
   reads it (#63). */
#define SPORT_GPS_SATS_DATA_ID 0x0410

/* Converts a telemetry value (volts, amps, metres, m/s, degrees) to the
   integer its data ID carries. */
typedef enum {
    SPORT_ENCODE_RAW,               /* cast straight to int32 -- test/baro's existing shape */
    SPORT_ENCODE_CENTIVOLTS,        /* volts -> volts*100 */
    SPORT_ENCODE_DECIAMPS,          /* amps -> amps*10 */
    SPORT_ENCODE_ALT_CM,            /* meters -> centimeters */
    SPORT_ENCODE_SPEED_KNOTS_X1000, /* m/s -> knots*1000 */
    SPORT_ENCODE_GPS_LAT,           /* degrees -> FrSky packed lat/lon, bit31 clear */
    SPORT_ENCODE_GPS_LON,           /* degrees -> FrSky packed lat/lon, bit31 set */
    SPORT_ENCODE_AOA_MODE_TARGET,   /* pitch mode -> mode<<16 | target*100, reading
                                        TELEM_FIELD_PITCH_TARGET itself (#63) */
    SPORT_ENCODE_GPS_DATE,          /* yymmdd -> yy<<24 | mm<<16 | dd<<8 | 0xFF */
    SPORT_ENCODE_GPS_TIME,          /* hhmmss -> hh<<24 | mm<<16 | ss<<8 */
    SPORT_ENCODE_CENTIDEGREES,      /* degrees -> degrees*100, rounded */
} SportEncodeKind;

/* What Helm answers, one value per poll in turn, as multi-value FrSky
   sensors do. Latitude and longitude share one ID; bit 31 tells them apart
   (sport_encode_gps_coord()). Satellites are sent without a fix too, the
   other GPS values aren't. */
static const struct {
    TelemetryField field;
    uint16_t dataId;
    SportEncodeKind encode;
} sport_fields[] = {
    {TELEM_FIELD_TEST, SPORT_TEST_DATA_ID, SPORT_ENCODE_RAW},
    {TELEM_FIELD_PITCH_MODE, SPORT_AOA_MODE_TARGET_DATA_ID, SPORT_ENCODE_AOA_MODE_TARGET},
    {TELEM_FIELD_BARO_PRESSURE, SPORT_BARO_PRESSURE_DATA_ID, SPORT_ENCODE_RAW},
    {TELEM_FIELD_BARO_TEMPERATURE, SPORT_BARO_TEMPERATURE_DATA_ID, SPORT_ENCODE_RAW},
#if HELM_HAS_BATTERY_SENSE
    {TELEM_FIELD_BATTERY_VOLTAGE, SPORT_VFAS_DATA_ID, SPORT_ENCODE_CENTIVOLTS},
    {TELEM_FIELD_BATTERY_CURRENT, SPORT_CURRENT_DATA_ID, SPORT_ENCODE_DECIAMPS},
#endif
#if HELM_HAS_GPS_UART_TRANSPORT
    {TELEM_FIELD_GPS_LATITUDE, SPORT_LATLONG_DATA_ID, SPORT_ENCODE_GPS_LAT},
    {TELEM_FIELD_GPS_LONGITUDE, SPORT_LATLONG_DATA_ID, SPORT_ENCODE_GPS_LON},
    {TELEM_FIELD_GPS_ALTITUDE, SPORT_GPS_ALT_DATA_ID, SPORT_ENCODE_ALT_CM},
    {TELEM_FIELD_GPS_SPEED, SPORT_SPEED_DATA_ID, SPORT_ENCODE_SPEED_KNOTS_X1000},
    {TELEM_FIELD_GPS_SATELLITES, SPORT_GPS_SATS_DATA_ID, SPORT_ENCODE_RAW},
    {TELEM_FIELD_GPS_DATE, SPORT_GPS_TIME_DATE_DATA_ID, SPORT_ENCODE_GPS_DATE},
    {TELEM_FIELD_GPS_TIME, SPORT_GPS_TIME_DATE_DATA_ID, SPORT_ENCODE_GPS_TIME},
#endif
#if HELM_FEATURE_BLACKBOX
    {TELEM_FIELD_LOG_STATE, SPORT_LOG_STATE_DATA_ID, SPORT_ENCODE_RAW},
    {TELEM_FIELD_LOG_FLASH_USED, SPORT_LOG_FLASH_USED_DATA_ID, SPORT_ENCODE_RAW},
#endif
#if HELM_HAS_EXT_I2C
    {TELEM_FIELD_MAG_HEADING, SPORT_MAG_HEADING_DATA_ID, SPORT_ENCODE_CENTIDEGREES},
#endif
};
#define SPORT_FIELD_COUNT (sizeof(sport_fields) / sizeof(sport_fields[0]))

/* FrSky's LATLONG format, from Betaflight's smartport.c: minutes * 10000
   ("(x + x/2) / 25" is degrees * 1e7 * 0.06), bit 30 set for S/W, bit 31
   set for longitude. */
static uint32_t sport_encode_gps_coord(float degrees, bool isLongitude) {
    float const absDegrees = degrees < 0.0f ? -degrees : degrees;
    uint32_t const scaledE7 = (uint32_t)(absDegrees * 10000000.0f);
    uint32_t packed = (scaledE7 + scaledE7 / 2) / 25U;

    if (isLongitude) {
        packed |= 0x80000000U;
    }
    if (degrees < 0.0f) {
        packed |= 0x40000000U;
    }
    return packed;
}

/* Scale factors as in Betaflight's smartport.c. */
static int32_t sport_encode_value(SportEncodeKind encode, float value) {
    switch (encode) {
    case SPORT_ENCODE_CENTIVOLTS:
        return (int32_t)(value * 100.0f);
    case SPORT_ENCODE_DECIAMPS:
        return (int32_t)(value * 10.0f);
    case SPORT_ENCODE_ALT_CM:
        return (int32_t)(value * 100.0f);
    case SPORT_ENCODE_SPEED_KNOTS_X1000:
        return (int32_t)(value * 1943.844f);
    case SPORT_ENCODE_GPS_LAT:
        return (int32_t)sport_encode_gps_coord(value, false);
    case SPORT_ENCODE_GPS_LON:
        return (int32_t)sport_encode_gps_coord(value, true);
    case SPORT_ENCODE_AOA_MODE_TARGET: {
        /* Reads the target itself; it's always OK (telemetry.c). */
        TelemetryEntry target;
        telemetry_get(TELEM_FIELD_PITCH_TARGET, &target);
        uint16_t const mode = (uint16_t)(int16_t)value;
        uint16_t const targetX100 = (uint16_t)(int16_t)(target.value * 100.0f);
        return (int32_t)(((uint32_t)mode << 16) | targetX100);
    }
    case SPORT_ENCODE_GPS_DATE:
    case SPORT_ENCODE_GPS_TIME: {
        /* Six decimal digits, two per byte from the top. */
        uint32_t const v = (uint32_t)value;
        uint32_t const packed = ((v / 10000U) << 24) | (((v / 100U) % 100U) << 16) | ((v % 100U) << 8);
        return (int32_t)(encode == SPORT_ENCODE_GPS_DATE ? packed | 0xFFU : packed);
    }
    case SPORT_ENCODE_CENTIDEGREES:
        return (int32_t)(value * 100.0f + (value < 0.0f ? -0.5f : 0.5f));
    case SPORT_ENCODE_RAW:
    default:
        return (int32_t)value;
    }
}

#define SPORT_START_STOP 0x7E
#define SPORT_DLE 0x7D
#define SPORT_DLE_XOR 0x20
#define SPORT_DATA_FRAME 0x10
#define SPORT_MAX_STUFFED_BYTES 16 /* worst case: 8 raw bytes, every one stuffed to 2 */

/* Appends `byte`, stuffed if it's a reserved value, and adds the
   unstuffed value to `checksum`. Ported from aoa-boat-controller's
   SportFrame, which follows Betaflight's smartport.c and frsky_crc.c. */
static void sport_append_stuffed(uint8_t *bytes, uint8_t *length, uint8_t byte, uint16_t *checksum) {
    *checksum = (uint16_t)(*checksum + byte);
    if (byte == SPORT_DLE || byte == SPORT_START_STOP) {
        bytes[(*length)++] = SPORT_DLE;
        bytes[(*length)++] = (uint8_t)(byte ^ SPORT_DLE_XOR);
    } else {
        bytes[(*length)++] = byte;
    }
}

/* Builds a frame: its frame ID, then 6 bytes of data, stuffed, with
   FrSky's checksum (sum as uint16, folded to 8 bits, 0xFF minus that).
   Returns its length. */
static uint8_t sport_build_frame(uint8_t *bytes, uint8_t frameId, uint8_t const data[6]) {
    uint8_t length = 0;
    uint16_t checksum = 0;

    sport_append_stuffed(bytes, &length, frameId, &checksum);
    for (uint8_t i = 0; i < 6U; i++) {
        sport_append_stuffed(bytes, &length, data[i], &checksum);
    }

    while (checksum > 0xFF) {
        checksum = (uint16_t)((checksum & 0xFF) + (checksum >> 8));
    }
    uint8_t const checksumByte = (uint8_t)(0xFF - checksum);

    /* The checksum byte isn't part of the sum; only its stuffing is wanted. */
    uint16_t discard = 0;
    sport_append_stuffed(bytes, &length, checksumByte, &discard);

    return length;
}

/* A data frame (type 0x10): data ID then value, both little-endian. */
static uint8_t sport_build_data_frame(uint8_t *bytes, uint16_t dataId, int32_t value) {
    uint8_t const data[6] = {
        (uint8_t)(dataId & 0xFF),         (uint8_t)((dataId >> 8) & 0xFF),
        (uint8_t)(value & 0xFF),          (uint8_t)((value >> 8) & 0xFF),
        (uint8_t)((value >> 16) & 0xFF), (uint8_t)((value >> 24) & 0xFF),
    };
    return sport_build_frame(bytes, SPORT_DATA_FRAME, data);
}

/* Receive state machine, one byte at a time. The push half is
   Betaflight's smartPortDataReceive(), which every Betaflight Lua script
   using MSP over telemetry relies on. Its checksum check (sum every byte,
   checksum included, fold, expect 0xFF) is the same algorithm as
   sport_build_data_frame()'s, seen from the other end. The poll marker and
   physical ID are never stuffed. */
typedef enum {
    SPORT_RX_IDLE,
    SPORT_RX_AWAITING_ID,
    SPORT_RX_PUSH_PAYLOAD,
} SportRxState;

static SportRxState sportRxState = SPORT_RX_IDLE;
static bool sportRxByteStuffing;

/* frameId (1) + valueId (2, LE) + data (4, LE), as Betaflight's
   smartPortPayload_t. */
static uint8_t sportPushBuf[7];
static uint8_t sportPushLen;
static uint16_t sportPushChecksum;

static uint32_t sportPollMarkerCount;
static uint32_t sportPollMatchCount;
static uint32_t sportCfgInCount;
static uint32_t sportCfgOutCount;

/* True once per poll addressed to SPORT_PHYSICAL_ID. A push frame is
   consumed and applied here and never reaches the caller. */
static bool sport_receive_byte(uint8_t b) {
    if (b == SPORT_START_STOP) {
        sportRxState = SPORT_RX_AWAITING_ID;
        sportRxByteStuffing = false;
        sportPollMarkerCount++;
        return false;
    }

    if (sportRxState == SPORT_RX_AWAITING_ID) {
        sportRxState = SPORT_RX_IDLE;
        if (b == SPORT_PHYSICAL_ID) {
            sportPollMatchCount++;
            return true;
        }
        if (b == SPORT_PUSH_PHYSICAL_ID) {
            sportRxState = SPORT_RX_PUSH_PAYLOAD;
            sportPushLen = 0;
            sportPushChecksum = 0;
        }
        return false;
    }

    if (sportRxState == SPORT_RX_PUSH_PAYLOAD) {
        if (b == SPORT_DLE) {
            sportRxByteStuffing = true;
            return false;
        }
        if (sportRxByteStuffing) {
            b = (uint8_t)(b ^ SPORT_DLE_XOR);
            sportRxByteStuffing = false;
        }

        if (sportPushLen < sizeof(sportPushBuf)) {
            sportPushBuf[sportPushLen++] = b;
            sportPushChecksum = (uint16_t)(sportPushChecksum + b);
            return false;
        }

        /* The checksum byte: the frame is complete either way, so resync to the
           next start byte whether it's valid or not, as Betaflight does. */
        sportRxState = SPORT_RX_IDLE;
        sportPushChecksum = (uint16_t)(sportPushChecksum + b);
        sportPushChecksum = (uint16_t)((sportPushChecksum & 0xFF) + (sportPushChecksum >> 8));
        if (sportPushChecksum != 0xFF) {
            return false;
        }

#if HELM_FEATURE_RADIO_CFG
        /* A chunk for the radio config task. Any other frame ID is
           ignored: the old trim push (0x50, #42) is retired. */
        if (sportPushBuf[0] == SPORT_RADIO_CFG_REQUEST_FRAME_ID &&
            radio_cfg_queue_chunk(&radio_cfg_link_sport, &sportPushBuf[1], SPORT_RADIO_CFG_CHUNK)) {
            sportCfgInCount++;
        }
#endif
        return false;
    }

    return false;
}

void sport_get_counters(uint32_t *pollMarkers, uint32_t *pollMatches) {
    *pollMarkers = sportPollMarkerCount;
    *pollMatches = sportPollMatchCount;
}

void sport_get_cfg_counters(uint32_t *chunksIn, uint32_t *chunksOut) {
    *chunksIn = sportCfgInCount;
    *chunksOut = sportCfgOutCount;
}

#if HELM_FEATURE_RADIO_CFG
/* A reply chunk of the radio config protocol in place of a telemetry
   value, if one is waiting. Short chunks are padded: a frame is always 6
   bytes, and the core ignores what follows the message. */
static bool sport_send_radio_cfg_reply(void) {
    uint8_t chunk[SPORT_RADIO_CFG_CHUNK] = {0};
    if (radio_cfg_take_chunk(&radio_cfg_link_sport, chunk) == 0U) {
        return false;
    }
    uint8_t frame[SPORT_MAX_STUFFED_BYTES];
    uint8_t const length = sport_build_frame(frame, SPORT_RADIO_CFG_REPLY_FRAME_ID, chunk);
    board_sport_uart_write(frame, length);
    sportCfgOutCount++;
    return true;
}
#endif

/* Round-robin index into sport_fields[]. A FAILED field is passed over for
   the next valid one within the same poll: the poll addresses the whole
   device, and the receiver polls a device that stays silent less often. */
static uint8_t sportFieldIndex;

static void sport_task(void *arg) {
    (void)arg;

    for (;;) {
        /* Woken by the UART interrupt; the protocol runs here, not in the ISR. */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        while (board_sport_uart_available()) {
            uint8_t const b = board_sport_uart_read_byte();
            if (sport_receive_byte(b)) {
#if HELM_FEATURE_RADIO_CFG
                if (sport_send_radio_cfg_reply()) {
                    continue;
                }
#endif
                TelemetryEntry entry;
                uint8_t fieldIndex;
                uint8_t tried = 0;
                do {
                    fieldIndex = sportFieldIndex;
                    sportFieldIndex = (uint8_t)((sportFieldIndex + 1) % SPORT_FIELD_COUNT);
                    telemetry_get(sport_fields[fieldIndex].field, &entry);
                } while (entry.status == TELEM_STATUS_FAILED && ++tried < SPORT_FIELD_COUNT);

                /* Nothing valid at all: stay silent rather than send a
                   made-up value. */
                if (entry.status != TELEM_STATUS_FAILED) {
                    int32_t const wireValue = sport_encode_value(sport_fields[fieldIndex].encode, entry.value);
                    uint8_t frame[SPORT_MAX_STUFFED_BYTES];
                    uint8_t const length = sport_build_data_frame(frame, sport_fields[fieldIndex].dataId, wireValue);
                    board_sport_uart_write(frame, length);
                }
            }
        }
    }
}

void sport_start(void) {
    /* Only when telemetry.source isn't none and telemetry.port is set
       (#103). The board says whether it can do S.Port on that port; if
       not, the task waits for bytes that never come. */
    uint32_t source = PARAM_PORT_SOURCE_NONE;
    uint32_t port = PARAM_PORT_UNSET;
    param_get_u32(PARAM_TELEMETRY_SOURCE, &source);
    param_get_u32(PARAM_TELEMETRY_PORT, &port);
    if (source == PARAM_PORT_SOURCE_NONE || port == PARAM_PORT_UNSET) {
        return;
    }

    TaskHandle_t task;
    /* Twice the minimum: the telemetry table and a frame on the stack. */
    xTaskCreate(sport_task, "sport", configMINIMAL_STACK_SIZE * 2, NULL, TASK_PRIO_LINK, &task);

    /* Before the UART is enabled, so the first byte has a task to wake. */
    board_sport_uart_set_rx_task(task);
    (void)board_sport_uart_init((uint8_t)port);
}

#endif /* HELM_HAS_SPORT_UART */
