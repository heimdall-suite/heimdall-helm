#include "imu_chip.h"

#include "board.h"

#include "FreeRTOS.h"
#include "task.h"

/* The IMU of matek_h743 and nexus_xr, on SPI (#26). Register map,
   WHO_AM_I, range and data rate settings and scale factors are from
   aoa-boat-controller's ImuReader, taken from Betaflight's
   accgyro_spi_icm426xx.c, and checked against its current source and
   Rotorflight's copy; the anti-alias filter values are Betaflight's too.

   Every 4 kHz sample goes through the chip's FIFO, and a read gives the
   mean of all since the last one (#49): imu.c reads every 20 ms, and one
   sample per 20 ms misses most of a fast turn and aliases vibration. No
   interrupt pin (imu.c polls) and no calibration (imu.c does it, #75).
   The blackbox gets every sample raw (imu_chip_raw(), #43). */

/* Register bank 0, where the chip starts and where this file leaves it. */
#define REG_DEVICE_CONFIG 0x11 /* soft reset */
#define REG_FIFO_CONFIG 0x16
#define REG_TEMP_DATA1 0x1D  /* 16 bits, high byte first */
#define REG_FIFO_COUNTH 0x2E   /* then FIFO_COUNTL: bytes, high byte first */
#define REG_FIFO_DATA 0x30
#define REG_SIGNAL_PATH_RESET 0x4B
#define REG_PWR_MGMT0 0x4E
#define REG_GYRO_CONFIG0 0x4F
#define REG_ACCEL_CONFIG0 0x50
#define REG_FIFO_CONFIG1 0x5F
#define REG_WHO_AM_I 0x75
#define REG_BANK_SEL 0x76

/* Bank 1: the gyro's anti-alias filter. Bank 2: the accel's. */
#define REG_GYRO_CONFIG_STATIC3 0x0C
#define REG_GYRO_CONFIG_STATIC4 0x0D
#define REG_GYRO_CONFIG_STATIC5 0x0E
#define REG_ACCEL_CONFIG_STATIC2 0x03
#define REG_ACCEL_CONFIG_STATIC3 0x04
#define REG_ACCEL_CONFIG_STATIC4 0x05

/* The anti-alias filter (datasheet 5.3), before the chip takes its 4 kHz
   samples: 997 Hz (Betaflight's values), well below the 2 kHz a 4 kHz
   rate can show. The engine's 367-667 Hz and its second harmonic up to
   about 1.3 kHz stay in the samples, unfolded, for the blackbox's
   spectrogram (#43); attitude averages them away over each 20 ms read.
   Sampling, not tuning: a hull's own vibration is for per-vehicle
   filters later. */
#define AAF_DELT 21U
#define AAF_DELTSQR 440U
#define AAF_BITSHIFT 6U

#define FIFO_CONFIG_STREAM 0x40         /* keep the newest when full */
#define FIFO_CONFIG1_ACCEL_GYRO_TEMP 0x07
#define SIGNAL_PATH_RESET_FIFO_FLUSH 0x02

/* A FIFO packet with accel and gyro (datasheet 6.1, packet 3): header,
   accel x y z, gyro x y z (high byte first), temperature (1 byte) and a
   timestamp (2). A good header is 0x68, give or take the two ODR-change
   bits. */
#define PACKET_LEN 16U
#define PACKET_HEADER_MASK 0xFCU
#define PACKET_HEADER_OK 0x68U
#define PACKET_NO_DATA (-32768)
#define FIFO_MAX_PACKETS 128U /* the FIFO's 2 KB: 32 ms at 4 kHz */
#define CHUNK_PACKETS 15U     /* 240 bytes: what one SPI read takes (len is 8 bits) */

#define DEVICE_CONFIG_SOFT_RESET_BIT (1 << 0)

/* PWR_MGMT0: bits[1:0] accel mode, bits[3:2] gyro mode (11 = Low Noise). */
#define PWR_MGMT0_ACCEL_MODE_LN (0x03 << 0)
#define PWR_MGMT0_GYRO_MODE_LN (0x03 << 2)
#define PWR_MGMT0_IDLE 0x00
#define PWR_MGMT0_LN_BOTH (PWR_MGMT0_ACCEL_MODE_LN | PWR_MGMT0_GYRO_MODE_LN)

/* GYRO_CONFIG0/ACCEL_CONFIG0: bits 7:5 range, bits 3:0 data rate.
   FS_SEL 0 is the largest range on the 42688P, +-2000 dps / +-16 g (other
   chips of the family need 1). ODR 4 is 4 kHz: 80 samples per 20 ms
   read, 1280 bytes. */
#define FULL_SCALE_MAX (0x00 << 5)
#define ODR_4KHZ 0x04
#define CONFIG_MAX_RANGE_4KHZ (FULL_SCALE_MAX | ODR_4KHZ)

#define WHO_AM_I_ICM42688P 0x47

/* +-2000dps range: 2000.0/32768 dps per LSB. */
#define GYRO_DPS_PER_LSB (2000.0f / 32768.0f)
/* +-16g range: 2048 LSB/g. */
#define ACCEL_G_PER_LSB (1.0f / 2048.0f)

static int16_t combine_big_endian(uint8_t high, uint8_t low) {
    return (int16_t)(((uint16_t)high << 8) | low);
}

/* Every this many reads, check that the chip is still configured: after a
   reset of its own (brownout, ESD) it answers, with its sensors off (#98). */
#define CONFIG_CHECK_EVERY_READS 50U

static uint8_t readsSinceCheck;

/* Each time the check found the chip no longer configured, and what it
   read the last time: PWR_MGMT0, GYRO_CONFIG0. */
static struct {
    uint32_t count;
    uint8_t seen[2];
} configLost;

uint32_t imu_chip_config_lost(uint8_t seen[2]) {
    seen[0] = configLost.seen[0];
    seen[1] = configLost.seen[1];
    return configLost.count;
}

bool imu_chip_init(void) {
    board_imu_spi_init();

    /* Reset, then sensors off before configuring, as both references. */
    if (!board_imu_spi_write_reg(REG_DEVICE_CONFIG, DEVICE_CONFIG_SOFT_RESET_BIT)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(1)); /* power-on/reset settling time */
    if (!board_imu_spi_write_reg(REG_PWR_MGMT0, PWR_MGMT0_IDLE)) {
        return false;
    }

    /* WHO_AM_I: up to 20 tries, 1 ms apart, as both references. */
    bool detected = false;
    for (uint8_t attempt = 0; attempt < 20; ++attempt) {
        vTaskDelay(pdMS_TO_TICKS(1));
        uint8_t whoAmI = 0;
        if (board_imu_spi_read_regs(REG_WHO_AM_I, &whoAmI, 1) && whoAmI == WHO_AM_I_ICM42688P) {
            detected = true;
            break;
        }
    }
    if (!detected) {
        return false;
    }

    /* Sensors on (low noise) before setting range and rate: the chip only
       takes them while on. */
    if (!board_imu_spi_write_reg(REG_PWR_MGMT0, PWR_MGMT0_LN_BOTH)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(1));

    if (!board_imu_spi_write_reg(REG_GYRO_CONFIG0, CONFIG_MAX_RANGE_4KHZ)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15)); /* settling after a rate change */
    if (!board_imu_spi_write_reg(REG_ACCEL_CONFIG0, CONFIG_MAX_RANGE_4KHZ)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    /* Anti-alias filters: bank 1 for the gyro, bank 2 for the accel, then
       back to bank 0. */
    uint8_t const deltSqrLow = (uint8_t)(AAF_DELTSQR & 0xFFU);
    uint8_t const shiftAndHigh = (uint8_t)((AAF_DELTSQR >> 8) | (AAF_BITSHIFT << 4));
    if (!board_imu_spi_write_reg(REG_BANK_SEL, 1U) ||
        !board_imu_spi_write_reg(REG_GYRO_CONFIG_STATIC3, (uint8_t)AAF_DELT) ||
        !board_imu_spi_write_reg(REG_GYRO_CONFIG_STATIC4, deltSqrLow) ||
        !board_imu_spi_write_reg(REG_GYRO_CONFIG_STATIC5, shiftAndHigh) ||
        !board_imu_spi_write_reg(REG_BANK_SEL, 2U) ||
        !board_imu_spi_write_reg(REG_ACCEL_CONFIG_STATIC2, (uint8_t)(AAF_DELT << 1)) ||
        !board_imu_spi_write_reg(REG_ACCEL_CONFIG_STATIC3, deltSqrLow) ||
        !board_imu_spi_write_reg(REG_ACCEL_CONFIG_STATIC4, shiftAndHigh) ||
        !board_imu_spi_write_reg(REG_BANK_SEL, 0U)) {
        (void)board_imu_spi_write_reg(REG_BANK_SEL, 0U);
        return false;
    }

    /* Every sample into the FIFO, from empty. */
    if (!board_imu_spi_write_reg(REG_FIFO_CONFIG1, FIFO_CONFIG1_ACCEL_GYRO_TEMP) ||
        !board_imu_spi_write_reg(REG_FIFO_CONFIG, FIFO_CONFIG_STREAM) ||
        !board_imu_spi_write_reg(REG_SIGNAL_PATH_RESET, SIGNAL_PATH_RESET_FIFO_FLUSH)) {
        return false;
    }

    readsSinceCheck = 0U;
    return true;
}

/* Temperature: raw / 132.48 + 25 deg C (datasheet, TEMP_DATA). From the
   register, not the FIFO: the FIFO's has 8 bits, half a degree a step. */
#define TEMP_LSB_PER_DEGC 132.48f
#define TEMP_OFFSET_DEGC 25.0f

float imu_chip_rate_hz(void) {
    return 4000.0f; /* ODR_4KHZ */
}

void imu_chip_scale(float *accel_g_per_lsb, float *gyro_dps_per_lsb) {
    *accel_g_per_lsb = ACCEL_G_PER_LSB;
    *gyro_dps_per_lsb = GYRO_DPS_PER_LSB;
}

/* Static, as the buffers below: the IMU task's stack is small, and only
   that task reads the chip. */
static uint8_t chunk[CHUNK_PACKETS * PACKET_LEN];
static int32_t sum[6];
static int16_t v[6];
static uint8_t regs[2]; /* FIFO count, temperature, config check */
/* The last read's samples as the chip gave them, for the blackbox (#43). */
static int16_t raw[FIFO_MAX_PACKETS][6];
static uint16_t rawCount;
static bool rawOverflowed;

int16_t const (*imu_chip_raw(uint16_t *count, bool *overflowed))[6] {
    *count = rawCount;
    *overflowed = rawOverflowed;
    return raw;
}

bool imu_chip_read(float accel_g[3], float gyro_dps[3], float *temp_c, uint16_t *samples) {
    *samples = 0U;
    rawCount = 0U;
    if (++readsSinceCheck >= CONFIG_CHECK_EVERY_READS) {
        readsSinceCheck = 0U;
        /* PWR_MGMT0, GYRO_CONFIG0 */
        if (!board_imu_spi_read_regs(REG_PWR_MGMT0, regs, sizeof(regs))) {
            return false;
        }
        if (regs[0] != PWR_MGMT0_LN_BOTH || regs[1] != CONFIG_MAX_RANGE_4KHZ) {
            /* Start the chip again now. Its FIFO can still be streaming,
               so the reads between checks would pass, and imu.c, which
               restarts only after reads fail in a row, never would: a
               read failed every 50, for good, each one restarting the
               attitude estimate (#175). */
            configLost.count++;
            configLost.seen[0] = regs[0];
            configLost.seen[1] = regs[1];
            (void)imu_chip_init();
            return false;
        }
    }

    if (!board_imu_spi_read_regs(REG_FIFO_COUNTH, regs, sizeof(regs))) {
        return false;
    }
    /* Whole packets only; a floating MISO line reads 0 or 0xFFFF, and its
       headers never pass. */
    uint16_t packets = (uint16_t)(((uint16_t)regs[0] << 8 | regs[1]) / PACKET_LEN);
    /* Full: the newest kept, so samples were lost before these. */
    rawOverflowed = packets >= FIFO_MAX_PACKETS;
    if (packets > FIFO_MAX_PACKETS) {
        packets = FIFO_MAX_PACKETS;
    }

    for (uint8_t i = 0; i < 6; i++) {
        sum[i] = 0;
    }
    uint16_t good = 0U;
    uint16_t left = packets;
    while (left > 0U) {
        uint16_t const n = left < CHUNK_PACKETS ? left : CHUNK_PACKETS;
        if (!board_imu_spi_read_regs(REG_FIFO_DATA, chunk, (uint8_t)(n * PACKET_LEN))) {
            return false;
        }
        for (uint16_t p = 0; p < n; p++) {
            uint8_t const *pk = &chunk[p * PACKET_LEN];
            int16_t *r = raw[packets - left + p];
            bool ok = (pk[0] & PACKET_HEADER_MASK) == PACKET_HEADER_OK;
            for (uint8_t i = 0; i < 6; i++) {
                v[i] = ok ? combine_big_endian(pk[1 + i * 2], pk[2 + i * 2]) : PACKET_NO_DATA;
                ok = ok && v[i] != PACKET_NO_DATA;
            }
            /* A bad packet keeps its place, all PACKET_NO_DATA. */
            for (uint8_t i = 0; i < 6; i++) {
                r[i] = ok ? v[i] : PACKET_NO_DATA;
            }
            if (!ok) {
                continue;
            }
            for (uint8_t i = 0; i < 6; i++) {
                sum[i] += v[i];
            }
            good++;
        }
        left = (uint16_t)(left - n);
    }
    if (good == 0U) {
        return false;
    }

    for (uint8_t axis = 0; axis < 3; ++axis) {
        accel_g[axis] = (float)sum[axis] / (float)good * ACCEL_G_PER_LSB;
        gyro_dps[axis] = (float)sum[3 + axis] / (float)good * GYRO_DPS_PER_LSB;
    }
    if (!board_imu_spi_read_regs(REG_TEMP_DATA1, regs, sizeof(regs))) {
        return false;
    }
    *temp_c = (float)combine_big_endian(regs[0], regs[1]) / TEMP_LSB_PER_DEGC + TEMP_OFFSET_DEGC;
    *samples = packets; /* the time they span: bad ones took their turn too */
    rawCount = packets;
    return true;
}
