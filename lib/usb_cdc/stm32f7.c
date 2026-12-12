#include "usb_cdc.h"

#include <string.h>

#include "usbd_cdc.h"
#include "usbd_core.h"
#include "usbd_desc.h"

/* USB CDC (OTG_FS) over ST's USB device library, STM32F7: the same as
   stm32h7.c without the H7's USB voltage detector. The board part (pins,
   clock, interrupt, descriptors) is in boards/nexus_xr/usbd_*.c. Not yet
   tried on hardware. */

#define RX_RING_SIZE 256U

static uint8_t rxRing[RX_RING_SIZE];
static volatile uint32_t rxHead = 0; /* next slot the ISR writes */
static volatile uint32_t rxTail = 0; /* next slot the reader takes */

static USBD_HandleTypeDef hUsbDeviceFS;
static uint8_t cdcRxBuffer[CDC_DATA_FS_MAX_PACKET_SIZE];

static int8_t cdc_init(void);
static int8_t cdc_deinit(void);
static int8_t cdc_control(uint8_t cmd, uint8_t *pbuf, uint16_t length);
static int8_t cdc_receive(uint8_t *buf, uint32_t *len);
static int8_t cdc_transmit_complete(uint8_t *buf, uint32_t *len, uint8_t epnum);

static USBD_CDC_ItfTypeDef cdcFops = {
    cdc_init,
    cdc_deinit,
    cdc_control,
    cdc_receive,
    cdc_transmit_complete,
};

/* ST CDC class callback: called once the class is registered. Hands the
   class our fixed receive buffer to fill on each incoming packet. */
static int8_t cdc_init(void) {
    USBD_CDC_SetTxBuffer(&hUsbDeviceFS, NULL, 0);
    USBD_CDC_SetRxBuffer(&hUsbDeviceFS, cdcRxBuffer);
    return (int8_t)USBD_OK;
}

/* ST CDC class callback: called on class deinit. Nothing to release --
   cdcRxBuffer is static, not allocated. */
static int8_t cdc_deinit(void) {
    return (int8_t)USBD_OK;
}

/* ST CDC class callback: handles CDC control requests (SET_LINE_CODING
   etc.). */
static int8_t cdc_control(uint8_t cmd, uint8_t *pbuf, uint16_t length) {
    (void)cmd;
    (void)pbuf;
    (void)length;
    /* No line-coding/control-line state to track for this CLI -- the
       host's terminal settings don't change how we frame bytes. */
    return (int8_t)USBD_OK;
}

/* Each received packet goes into our ring for usb_cdc_read(), then the
   endpoint is re-armed. */
static int8_t cdc_receive(uint8_t *buf, uint32_t *len) {
    /* Interrupt context: a full ring drops bytes rather than block. */
    for (uint32_t i = 0; i < *len; i++) {
        uint32_t const next = (rxHead + 1U) % RX_RING_SIZE;
        if (next != rxTail) {
            rxRing[rxHead] = buf[i];
            rxHead = next;
        }
    }

    USBD_CDC_ReceivePacket(&hUsbDeviceFS);
    return (int8_t)USBD_OK;
}

/* Nothing to do: usb_cdc_write() polls TxState instead. */
static int8_t cdc_transmit_complete(uint8_t *buf, uint32_t *len, uint8_t epnum) {
    (void)buf;
    (void)len;
    (void)epnum;
    return (int8_t)USBD_OK;
}

void usb_cdc_init(void) {
    USBD_Init(&hUsbDeviceFS, &HELM_USBD_Desc, 0);
    USBD_RegisterClass(&hUsbDeviceFS, USBD_CDC_CLASS);
    USBD_CDC_RegisterInterface(&hUsbDeviceFS, &cdcFops);
    USBD_Start(&hUsbDeviceFS);

    /* No USB voltage detector to enable: that is H7-only. */
}

uint32_t usb_cdc_read(uint8_t *buf, uint32_t maxLen) {
    uint32_t count = 0;
    while (count < maxLen && rxTail != rxHead) {
        buf[count] = rxRing[rxTail];
        rxTail = (rxTail + 1U) % RX_RING_SIZE;
        count++;
    }
    return count;
}

#define WRITE_CHUNK 1024U

/* Spins until the transfer in flight is done. Bounded, so a PC that
   stopped reading can't hang the CLI. */
static void wait_tx_idle(USBD_CDC_HandleTypeDef *cdc) {
    uint32_t guard = 1000000U;
    while (cdc->TxState != 0U && guard > 0U) {
        guard--;
    }
}

/* usb_cdc_write_queued()'s copies, used in turn: while one is sent, the
   other is filled. One 2 KiB transfer each, a flash page. */
#define QUEUE_BYTES 2048U
static uint8_t queue[2][QUEUE_BYTES];
static uint32_t queueNext;

void usb_cdc_write_queued(const uint8_t *buf, uint32_t len) {
    USBD_CDC_HandleTypeDef *cdc = (USBD_CDC_HandleTypeDef *)hUsbDeviceFS.pClassData;
    if (cdc == NULL) {
        return;
    }
    while (len > 0U) {
        uint32_t const chunk = len > QUEUE_BYTES ? QUEUE_BYTES : len;
        /* Free: its transfer was finished before the one in flight began. */
        uint8_t *const q = queue[queueNext];
        queueNext ^= 1U;
        memcpy(q, buf, chunk);
        wait_tx_idle(cdc);
        USBD_CDC_SetTxBuffer(&hUsbDeviceFS, q, chunk);
        USBD_CDC_TransmitPacket(&hUsbDeviceFS);
        buf += chunk;
        len -= chunk;
    }
}

void usb_cdc_write(const uint8_t *buf, uint32_t len) {
    USBD_CDC_HandleTypeDef *cdc = (USBD_CDC_HandleTypeDef *)hUsbDeviceFS.pClassData;
    if (cdc == NULL) {
        return; /* not enumerated yet -- nothing to write to */
    }

    /* Up to WRITE_CHUNK bytes per transfer: the USB stack splits it into
       packets and ends it with a zero-length one when it needs to. One
       packet per transfer gave 48 kB/s (#43's `log read`): the PC took
       one transfer per 1 ms frame. */
    uint32_t sent = 0;
    while (sent < len) {
        uint32_t const chunk = (len - sent) > WRITE_CHUNK ? WRITE_CHUNK : (len - sent);

        /* Wait until the previous chunk is sent. A bounded spin, fine for a
           console, not for anything that controls the boat. */
        wait_tx_idle(cdc);

        USBD_CDC_SetTxBuffer(&hUsbDeviceFS, (uint8_t *)(buf + sent), chunk);
        USBD_CDC_TransmitPacket(&hUsbDeviceFS);
        sent += chunk;
    }

    /* Also wait for the last chunk (#69): USB sends straight from the
       caller's buffer, and a reused buffer garbled `cfg params`. */
    wait_tx_idle(cdc);
}
