#include "imu_chip.h"

#include "board.h"

#include "FreeRTOS.h"
#include "task.h"

/* afroflight32's IMU, on I2C2 (#27). Register map, WHO_AM_I and init
   sequence are from Betaflight's accgyro_mpu6500.c and accgyro_mpu.c.

   +-2000 dps / +-16 g, as on matek_h743.

   Every sample goes through the chip's FIFO, and a read gives the mean
   of all since the last one, as icm42688p.c (#169): imu.c reads every
   20 ms, and one sample per 20 ms misses most of a fast turn and folds
   vibration into the reading.

   500 Hz, gyro and accel both filtered on the chip at 92 Hz (DLPF_CFG
   and A_DLPF_CFG 2): well below the 250 Hz a 500 Hz rate can show, and
   above attitude's own 40 Hz low-pass (att.lowpass). Not 1 kHz: the
   FIFO is read over polled I2C, about 22.5 us a byte at 400 kHz, so
   1 kHz would hold the CPU about 6.3 ms of every 20 (500 Hz: 3.2 ms).
   SMPLRT_DIV only divides while DLPF_CFG is 1-6; with 0, the setting
   before #169, the gyro ran at 8 kHz. aoa-boat-controller ran a 41 Hz
   gyro and a 5 Hz accel filter on the chip; Helm filters the accel in
   software instead, settable per vehicle. */

#define MPU_RA_SMPLRT_DIV 0x19
#define MPU_RA_CONFIG 0x1A /* bit 6 FIFO_MODE, bits[2:0] DLPF_CFG */
#define MPU_RA_GYRO_CONFIG 0x1B
#define MPU_RA_ACCEL_CONFIG 0x1C
#define MPU_RA_ACCEL_CONFIG2 0x1D /* bit 3 ACCEL_FCHOICE_B, bits[2:0] A_DLPF_CFG */
#define MPU_RA_FIFO_EN 0x23
#define MPU_RA_TEMP_OUT_H 0x41
#define MPU_RA_SIGNAL_PATH_RESET 0x68
#define MPU_RA_USER_CTRL 0x6A
#define MPU_RA_PWR_MGMT_1 0x6B
#define MPU_RA_FIFO_COUNTH 0x72 /* then FIFO_COUNTL: bytes, high byte first */
#define MPU_RA_FIFO_R_W 0x74
#define MPU_RA_WHO_AM_I 0x75

#define MPU6500_ADDR 0x68 /* 7-bit I2C address */
#define MPU6500_WHO_AM_I 0x70 /* MPU6500; an MPU9250 would answer 0x71 */

#define PWR_MGMT_1_RESET (1 << 7)
#define PWR_MGMT_1_CLK_PLL 0x01 /* CLKSEL=1: PLL with X-axis gyro reference */

/* GYRO_CONFIG/ACCEL_CONFIG bits 4:3: 3 is the largest range. */
#define GYRO_FS_SEL_2000DPS (0x03 << 3)
#define ACCEL_FS_SEL_16G (0x03 << 3)

/* CONFIG: FIFO_MODE 1 stops writing when the FIFO is full, rather than
   overwriting the oldest: its 512 bytes aren't whole packets, so an
   overwrite would leave the reads out of step. Gyro 92 Hz, 1 kHz inside
   the chip. */
#define CONFIG_FIFO_STOP_DLPF_92HZ ((1 << 6) | 0x02)
#define ACCEL_CONFIG2_DLPF_92HZ 0x02
#define SMPLRT_DIV_500HZ 0x01 /* 1 kHz / (1 + 1) */
#define SAMPLE_RATE_HZ 500.0f

/* FIFO_EN: temperature, gyro x y z and accel. A packet is accel x y z,
   temperature, gyro x y z, high byte first (register order).

   The temperature is there to catch a read out of step: the packets have
   no header, and on the bench (2026-12-15) the reads slipped once, after
   which every packet was read a few bytes off and the gyro showed
   1800 deg/s on a still board, until a restart. Cause not found; the
   HAL's polled I2C receive guards its last bytes as ST says. ArduPilot
   (AP_InertialSensor_Invensense) does the same: each packet's
   temperature must be close to the temperature register's, or the FIFO
   is emptied and the read fails. */
#define FIFO_EN_TEMP_GYRO_ACCEL 0xF8
#define USER_CTRL_FIFO_EN (1 << 6)
#define USER_CTRL_FIFO_RST (1 << 2)
#define PACKET_LEN 14U
#define FIFO_BYTES 512U
#define FIFO_MAX_PACKETS (FIFO_BYTES / PACKET_LEN) /* 36: 72 ms at 500 Hz */
/* Read in chunks this size: 10 packets is 20 ms at 500 Hz, so one I2C
   read, usually. Static: the IMU task's stack is 384 bytes. */
#define CHUNK_PACKETS 10U
/* 2 deg C: a packet out of step puts accel or gyro bytes here instead. */
#define TEMP_MATCH_LSB 668

/* +-2000dps range: 2000.0/32768 dps per LSB -- same convention (and same
   physical result) as icm42688p.c's own GYRO_DPS_PER_LSB. */
#define GYRO_DPS_PER_LSB (2000.0f / 32768.0f)
/* +-16g range: 2048 LSB/g (Betaflight's own acc_1G = 512*4 for this
   exact range/chip). */
#define ACCEL_G_PER_LSB (1.0f / 2048.0f)

static int16_t combine_big_endian(uint8_t high, uint8_t low) {
    return (int16_t)(((uint16_t)high << 8) | low);
}

/* Empties the FIFO and starts it again: at start, and after it filled. */
static bool fifo_reset(void) {
    return board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_USER_CTRL, 0x00) &&
           board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_USER_CTRL, USER_CTRL_FIFO_RST) &&
           board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_USER_CTRL, USER_CTRL_FIFO_EN);
}

bool imu_chip_init(void) {
    board_i2c2_init();

    uint8_t whoAmI = 0;
    if (!board_i2c2_read_regs(MPU6500_ADDR, MPU_RA_WHO_AM_I, &whoAmI, 1) || whoAmI != MPU6500_WHO_AM_I) {
        return false;
    }

    /* Reset, reset signal paths, wake: Betaflight's order and delays. */
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_PWR_MGMT_1, PWR_MGMT_1_RESET)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_SIGNAL_PATH_RESET, 0x07)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_PWR_MGMT_1, 0x00)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_PWR_MGMT_1, PWR_MGMT_1_CLK_PLL)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_GYRO_CONFIG, GYRO_FS_SEL_2000DPS)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_ACCEL_CONFIG, ACCEL_FS_SEL_16G)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_ACCEL_CONFIG2, ACCEL_CONFIG2_DLPF_92HZ)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_CONFIG, CONFIG_FIFO_STOP_DLPF_92HZ)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_SMPLRT_DIV, SMPLRT_DIV_500HZ)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    /* Every sample into the FIFO, from empty. */
    return board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_FIFO_EN, FIFO_EN_TEMP_GYRO_ACCEL) && fifo_reset();
}

/* Temperature: raw / 333.87 + 21 deg C (MPU-6500 register map, TEMP_OUT). */
#define TEMP_LSB_PER_DEGC 333.87f
#define TEMP_OFFSET_DEGC 21.0f

static uint8_t chunk[CHUNK_PACKETS * PACKET_LEN];
static int32_t sum[6];
static uint8_t regs[2]; /* FIFO count, temperature */
static uint32_t fifoResets;

/* Empties the FIFO after a read that may have left it out of step, or
   lost samples. */
static void start_over(void) {
    fifoResets++;
    (void)fifo_reset();
}

uint32_t imu_chip_fifo_resets(void) {
    return fifoResets;
}

bool imu_chip_read(float accel_g[3], float gyro_dps[3], float *temp_c, uint16_t *samples) {
    *samples = 0U;
    /* The temperature first: what every packet's must be close to. */
    if (!board_i2c2_read_regs(MPU6500_ADDR, MPU_RA_TEMP_OUT_H, regs, sizeof(regs))) {
        return false;
    }
    int16_t const temp = combine_big_endian(regs[0], regs[1]);

    if (!board_i2c2_read_regs(MPU6500_ADDR, MPU_RA_FIFO_COUNTH, regs, sizeof(regs))) {
        return false;
    }
    uint16_t const bytes = (uint16_t)((uint16_t)regs[0] << 8 | regs[1]);
    /* More than the FIFO holds is a bad read: start from empty. None: the
       chip has stopped, or reset itself and its FIFO is off (#98); imu.c
       starts it again. */
    if (bytes > FIFO_BYTES) {
        start_over();
        return false;
    }
    uint16_t const packets = (uint16_t)(bytes / PACKET_LEN);
    if (packets == 0U) {
        return false;
    }
    /* Full: the chip stopped writing (FIFO_MODE), so samples were lost
       after these, and a part packet may be at the end. */
    bool const full = packets >= FIFO_MAX_PACKETS;

    for (uint8_t i = 0; i < 6; i++) {
        sum[i] = 0;
    }
    uint16_t left = packets;
    while (left > 0U) {
        uint16_t const n = left < CHUNK_PACKETS ? left : CHUNK_PACKETS;
        /* A failed read may have taken part of a packet. */
        if (!board_i2c2_read_regs(MPU6500_ADDR, MPU_RA_FIFO_R_W, chunk, (uint8_t)(n * PACKET_LEN))) {
            start_over();
            return false;
        }
        for (uint16_t p = 0; p < n; p++) {
            uint8_t const *pk = &chunk[p * PACKET_LEN];
            int32_t const packetTemp = combine_big_endian(pk[6], pk[7]);
            if (packetTemp - temp > TEMP_MATCH_LSB || temp - packetTemp > TEMP_MATCH_LSB) {
                start_over();
                return false;
            }
            for (uint8_t i = 0; i < 3; i++) {
                sum[i] += combine_big_endian(pk[i * 2], pk[i * 2 + 1]);
                sum[3 + i] += combine_big_endian(pk[8 + i * 2], pk[9 + i * 2]);
            }
        }
        left = (uint16_t)(left - n);
    }
    /* Start from empty, so the next read begins on a packet. */
    if (full) {
        start_over();
    }

    for (uint8_t axis = 0; axis < 3; ++axis) {
        accel_g[axis] = (float)sum[axis] / (float)packets * ACCEL_G_PER_LSB;
        gyro_dps[axis] = (float)sum[3 + axis] / (float)packets * GYRO_DPS_PER_LSB;
    }
    *temp_c = (float)temp / TEMP_LSB_PER_DEGC + TEMP_OFFSET_DEGC;
    *samples = packets;
    return true;
}

float imu_chip_rate_hz(void) {
    return SAMPLE_RATE_HZ;
}

/* No raw samples: keeping a FIFO's worth for the blackbox would cost
   432 bytes of RAM, and afroflight32 has no blackbox yet. */
int16_t const (*imu_chip_raw(uint16_t *count, bool *overflowed))[6] {
    *count = 0U;
    *overflowed = false;
    return NULL;
}

void imu_chip_scale(float *accel_g_per_lsb, float *gyro_dps_per_lsb) {
    *accel_g_per_lsb = ACCEL_G_PER_LSB;
    *gyro_dps_per_lsb = GYRO_DPS_PER_LSB;
}
