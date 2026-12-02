#include "usb_cdc.h"
#include "usbd_cdc.h"
#include "usbd_core.h"
#include "usbd_desc.h"

/* USB CDC (OTG_FS) over ST's USB device library: the CDC callbacks that
   ST's usbd_cdc_if_template leaves to the user. The board part (pins,
   clock, interrupt, descriptors) is in boards/matek_h743/usbd_*.c. */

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

    /* The USB transceiver has its own supply with its own level detector.
       Without enabling it every call above still succeeds, but the PC never
       sees the device (seen on the bench). From Betaflight's
       serial_usb_vcp.c, delay included: "Cold boot failures observed without
       this, even when USB cable is not connected". */
    HAL_PWREx_EnableUSBVoltageDetector();
    HAL_Delay(100);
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

void usb_cdc_write(const uint8_t *buf, uint32_t len) {
    USBD_CDC_HandleTypeDef *cdc = (USBD_CDC_HandleTypeDef *)hUsbDeviceFS.pClassData;
    if (cdc == NULL) {
        return; /* not enumerated yet -- nothing to write to */
    }

    uint32_t sent = 0;
    while (sent < len) {
        uint32_t const chunk = (len - sent) > CDC_DATA_FS_MAX_PACKET_SIZE ? CDC_DATA_FS_MAX_PACKET_SIZE
                                                                           : (len - sent);

        /* Wait until the previous chunk is sent. A bounded spin, fine for a
           console, not for anything that controls the boat. */
        uint32_t guard = 1000000U;
        while (cdc->TxState != 0U && guard > 0U) {
            guard--;
        }

        USBD_CDC_SetTxBuffer(&hUsbDeviceFS, (uint8_t *)(buf + sent), chunk);
        USBD_CDC_TransmitPacket(&hUsbDeviceFS);
        sent += chunk;
    }

    /* Also wait for the last chunk (#69): USB sends straight from the
       caller's buffer, and a reused buffer garbled `cfg params`. Bounded, so
       a PC that stopped reading can't hang the CLI. */
    uint32_t guard = 1000000U;
    while (cdc->TxState != 0U && guard > 0U) {
        guard--;
    }
}
