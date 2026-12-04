#ifndef LINNET_N58_OS_USB_H
#define LINNET_N58_OS_USB_H
#include <stdbool.h>
#include <stdint.h>
/* Native DWC ownership. Explicit Link candidates carry the standard protocol
 * over Apple's Windows control driver; CDC and Disk Mode remain separate. */
bool ln_n58_os_usb_init(void);
bool ln_n58_os_usb_poll(void);
/* Freeze vendor mutations and expose only diagnostics during a bounded panic. */
bool ln_n58_os_usb_fault(void);
/* Disconnect from the host before standby. Stop the controller at handoff. */
bool ln_n58_os_usb_stop(void);
uint32_t ln_n58_os_usb_stop_proof(void);
void ln_n58_os_return(void);
#endif
