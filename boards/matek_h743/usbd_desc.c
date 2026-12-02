#include "usbd_desc.h"
#include "usbd_core.h"
#include "usbd_conf.h"

/* USB descriptors, from ST's usbd_desc_template.c with real values.
   0483:5740 is ST's published Virtual COM Port pair, different from the
   ROM bootloader's 0483:df11, so the PC can tell "running, CLI" from "in
   DFU" apart. */

#define USBD_VID 0x0483U
#define USBD_PID 0x5740U
#define USBD_LANGID_STRING 0x0409U /* en-US */
#define USBD_MANUFACTURER_STRING "heimdall-suite"
#define USBD_PRODUCT_FS_STRING "heimdall-helm CLI (matek_h743)"
#define USBD_CONFIGURATION_FS_STRING "heimdall-helm CDC Config"
#define USBD_INTERFACE_FS_STRING "heimdall-helm CDC Interface"

#define DEVICE_ID1 (UID_BASE)
#define DEVICE_ID2 (UID_BASE + 0x4U)
#define DEVICE_ID3 (UID_BASE + 0x8U)
#define USB_SIZ_STRING_SERIAL 0x1AU

static uint8_t *device_descriptor(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *lang_id_descriptor(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *manufacturer_descriptor(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *product_descriptor(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *serial_descriptor(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *config_descriptor(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *interface_descriptor(USBD_SpeedTypeDef speed, uint16_t *length);
static void int_to_unicode(uint32_t value, uint8_t *pbuf, uint8_t len);
static void fill_serial_number(void);

USBD_DescriptorsTypeDef HELM_USBD_Desc = {
    device_descriptor,
    lang_id_descriptor,
    manufacturer_descriptor,
    product_descriptor,
    serial_descriptor,
    config_descriptor,
    interface_descriptor,
};

__ALIGN_BEGIN static uint8_t deviceDesc[USB_LEN_DEV_DESC] __ALIGN_END = {
    0x12,                 /* bLength */
    USB_DESC_TYPE_DEVICE,  /* bDescriptorType */
    0x00, 0x02,            /* bcdUSB = 2.00 */
    /* bDeviceClass 0x02 (CDC), as Betaflight's H7 descriptor. With 0x00 and
       no interface association descriptor, Windows didn't tie the two CDC
       interfaces together (Device Manager codes 28 and 10). */
    0x02,                  /* bDeviceClass */
    0x00,                  /* bDeviceSubClass */
    0x00,                  /* bDeviceProtocol */
    USB_MAX_EP0_SIZE,      /* bMaxPacketSize0 */
    LOBYTE(USBD_VID), HIBYTE(USBD_VID),
    LOBYTE(USBD_PID), HIBYTE(USBD_PID),
    0x00, 0x02,            /* bcdDevice = 2.00 */
    USBD_IDX_MFC_STR,
    USBD_IDX_PRODUCT_STR,
    USBD_IDX_SERIAL_STR,
    USBD_MAX_NUM_CONFIGURATION,
};

__ALIGN_BEGIN static uint8_t langIdDesc[USB_LEN_LANGID_STR_DESC] __ALIGN_END = {
    USB_LEN_LANGID_STR_DESC,
    USB_DESC_TYPE_STRING,
    LOBYTE(USBD_LANGID_STRING), HIBYTE(USBD_LANGID_STRING),
};

__ALIGN_BEGIN static uint8_t stringSerial[USB_SIZ_STRING_SERIAL] __ALIGN_END = {
    USB_SIZ_STRING_SERIAL,
    USB_DESC_TYPE_STRING,
};

__ALIGN_BEGIN static uint8_t strDescScratch[USBD_MAX_STR_DESC_SIZ] __ALIGN_END;

/* ---- Descriptor accessors, ST's template shape. ---- */

static uint8_t *device_descriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
    (void)speed;
    *length = sizeof(deviceDesc);
    return deviceDesc;
}

static uint8_t *lang_id_descriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
    (void)speed;
    *length = sizeof(langIdDesc);
    return langIdDesc;
}

static uint8_t *manufacturer_descriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
    (void)speed;
    USBD_GetString((uint8_t *)USBD_MANUFACTURER_STRING, strDescScratch, length);
    return strDescScratch;
}

static uint8_t *product_descriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
    (void)speed;
    USBD_GetString((uint8_t *)USBD_PRODUCT_FS_STRING, strDescScratch, length);
    return strDescScratch;
}

static uint8_t *serial_descriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
    (void)speed;
    *length = USB_SIZ_STRING_SERIAL;
    fill_serial_number();
    return stringSerial;
}

static uint8_t *config_descriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
    (void)speed;
    USBD_GetString((uint8_t *)USBD_CONFIGURATION_FS_STRING, strDescScratch, length);
    return strDescScratch;
}

static uint8_t *interface_descriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
    (void)speed;
    USBD_GetString((uint8_t *)USBD_INTERFACE_FS_STRING, strDescScratch, length);
    return strDescScratch;
}

/* USB serial number from the chip's 96-bit unique ID, so every board has
   its own. */
static void fill_serial_number(void) {
    uint32_t const id0 = *(uint32_t *)DEVICE_ID1 + *(uint32_t *)DEVICE_ID3;
    uint32_t const id1 = *(uint32_t *)DEVICE_ID2;

    int_to_unicode(id0, &stringSerial[2], 8U);
    int_to_unicode(id1, &stringSerial[18], 4U);
}

/* Writes value's most-significant len nibbles as hex ASCII characters
   into pbuf, each padded to a UTF-16LE code unit (low byte = char, high
   byte = 0) as USB string descriptors require. */
static void int_to_unicode(uint32_t value, uint8_t *pbuf, uint8_t len) {
    for (uint8_t idx = 0U; idx < len; idx++) {
        uint8_t const nibble = (uint8_t)(value >> 28);
        pbuf[2U * idx] = (nibble < 0xAU) ? (uint8_t)(nibble + '0') : (uint8_t)(nibble + 'A' - 10U);
        pbuf[2U * idx + 1U] = 0U;
        value <<= 4;
    }
}
