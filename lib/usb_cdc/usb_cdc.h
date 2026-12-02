#ifndef HELM_USB_CDC_H
#define HELM_USB_CDC_H

#include <stdint.h>

/* Byte stream for the CLI, one file per chip: stm32h7.c is native USB CDC
   (the board part is in boards/matek_h743/usbd_*.c); stm32f1.c is USART1
   behind afroflight32's onboard USB-serial converter. Both look the same
   to lib/cli. A board opts in through platformio.ini's
   custom_helm_usb_cdc. */

/* Starts the transport. After HAL_Init()/board_init(): it needs SysTick. */
void usb_cdc_init(void);

/* Non-blocking: copies up to maxLen received bytes, returns how many.
   Poll it with a short delay, don't spin. */
uint32_t usb_cdc_read(uint8_t *buf, uint32_t maxLen);

/* Queues len bytes for transmission to the host. */
void usb_cdc_write(const uint8_t *buf, uint32_t len);

#endif /* HELM_USB_CDC_H */
