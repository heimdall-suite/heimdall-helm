#ifndef HELM_HBB_H
#define HELM_HBB_H

/* The Helm blackbox log format (#43), "hbb". Written by the firmware
   (blackbox.c), read by the PC tool (tools/blackbox/) and the tests: the
   one definition of the format. No board or FreeRTOS code here.

   A log is a sequence of records, little-endian:
     type  u8
     len   u16  payload bytes
     payload
   A reader skips a type it doesn't know, so new types never break old
   readers; a known type may grow at its end, and readers ignore the
   extra bytes. Change the meaning of a field: bump HBB_VERSION.

   The first record is HBB_HEADER, then HBB_PARAMS. Then, interleaved in
   the order they were written:
   - HBB_IMU: one per IMU read, every sample the chip took (4 kHz on
     nexus_xr), raw and in chip axes. Numbered: a jump means samples
     were lost.
   - HBB_STATE: one per servo frame: attitude, receiver, outputs, link.
   - HBB_STATS: once a second and at the end: what was dropped. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HBB_VERSION 1U
#define HBB_MAGIC "HELMLOG" /* 8 bytes with its NUL, at the header's start */
#define HBB_RECORD_HEADER_BYTES 3U

enum {
    HBB_HEADER = 0x01,
    HBB_PARAMS = 0x02,
    HBB_IMU = 0x10,
    HBB_STATE = 0x11,
    HBB_STATS = 0x20,
};

#define HBB_MAX_CHANNELS 16U
#define HBB_MAX_SERVOS 8U
#define HBB_NO_DATA (-32768) /* a raw sample the chip didn't deliver */

typedef struct {
    uint16_t version;
    char board[24];
    char firmware[40];
    uint32_t startMs;              /* board uptime when the log began */
    uint32_t imuRateHz;            /* as configured */
    uint32_t imuMeasuredMilliHz;   /* against the board's crystal; 0 = not yet */
    uint32_t framePeriodUs;        /* the servo frame: HBB_STATE's rate */
    float accelGPerLsb;
    float gyroDpsPerLsb;
    float chipToBoard[3][3];       /* the board's: chip axes -> forward, right, down */
    float rotation[3][3];          /* in use: chip axes -> boat axes, mounting and level included */
    bool calibrated;               /* `imu calibrate` has been run */
    float gyroBiasDps[3];          /* in use, chip axes */
} HbbHeader;

typedef struct {
    uint32_t first;  /* the first sample's number, counting from boot */
    uint32_t tickMs; /* when it was read */
    bool overflowed; /* the chip's FIFO was full: samples lost before these */
    uint16_t count;
    uint8_t const *samples; /* count x 6 x int16: accel x y z, gyro x y z, LSB */
} HbbImu;

typedef struct {
    uint32_t tickMs;
    float pitchDeg, rollDeg;
    float pitchRateDps, rollRateDps;
    uint8_t attitudeStatus; /* AttitudeStatus */
    float trust;            /* 0..1 */
    uint8_t rxStatus;       /* RxStatus: 0 OK, 1 failsafe */
    uint8_t pitchMode;      /* PitchMode */
    uint16_t pitchTarget;   /* raw channel value */
    uint8_t channelCount;
    uint16_t channels[HBB_MAX_CHANNELS]; /* raw, as the receiver sent them */
    uint8_t servoCount;
    uint16_t servos[HBB_MAX_SERVOS]; /* us written, 0 = no pulses */
    bool linkValid;
    int16_t rssi1Dbm, rssi2Dbm;
    uint8_t linkQuality; /* % */
    int8_t snrDb;
    int16_t downRssiDbm;
    uint8_t downLinkQuality;
} HbbState;

typedef struct {
    uint32_t tickMs;
    uint32_t droppedRecords; /* since the log began: the buffer was full */
    uint32_t droppedBytes;
    uint32_t imuMeasuredMilliHz;
    uint32_t flashDroppedBytes; /* the flash was full */
} HbbStats;

/* ---- Writing ---- */

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool overflow; /* something didn't fit: don't use the record */
} HbbWriter;

void hbb_writer_init(HbbWriter *w, uint8_t *buf, size_t cap);
/* Each appends one whole record. False if it didn't fit. */
bool hbb_put_header(HbbWriter *w, HbbHeader const *h);
/* A params record: begin, one param per call, end. */
void hbb_params_begin(HbbWriter *w, uint16_t count);
void hbb_params_add(HbbWriter *w, char const *name, uint32_t value);
bool hbb_params_end(HbbWriter *w);
bool hbb_put_imu(HbbWriter *w, uint32_t first, uint32_t tickMs, bool overflowed, int16_t const (*samples)[6],
                 uint16_t count);
bool hbb_put_state(HbbWriter *w, HbbState const *s);
bool hbb_put_stats(HbbWriter *w, HbbStats const *s);

/* The size hbb_put_imu() needs. */
size_t hbb_imu_record_bytes(uint16_t count);

/* ---- Reading ---- */

typedef struct {
    uint8_t type;
    uint16_t len;
    uint8_t const *payload;
} HbbRecord;

/* The record at *pos, and moves *pos past it. False at the end, or if the
   rest is shorter than a record says (a log cut off mid-record). */
bool hbb_next(uint8_t const *data, size_t size, size_t *pos, HbbRecord *rec);

/* False if the record is too short or not that type. */
bool hbb_get_header(HbbRecord const *rec, HbbHeader *out);
bool hbb_get_imu(HbbRecord const *rec, HbbImu *out);
void hbb_imu_sample(HbbImu const *imu, uint16_t i, int16_t out[6]);
bool hbb_get_state(HbbRecord const *rec, HbbState *out);
bool hbb_get_stats(HbbRecord const *rec, HbbStats *out);

/* Params: *count of them; then hbb_param_next() from *pos = 0 until it
   returns false. name gets up to nameCap - 1 chars. */
bool hbb_get_params(HbbRecord const *rec, uint16_t *count);
bool hbb_param_next(HbbRecord const *rec, size_t *pos, char *name, size_t nameCap, uint32_t *value);

#endif /* HELM_HBB_H */
