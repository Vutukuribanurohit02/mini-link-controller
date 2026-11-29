/**
 * @file mlc_loader.h
 * @brief Firmware update over the link: hand control to the RAM-resident loader.
 */
#ifndef MLC_LOADER_H
#define MLC_LOADER_H

#include <stdint.h>

#define MLC_LOADER_IMEM_SIZE   (64U * 1024U)
#define MLC_LOADER_BOOT_MAGIC  (0x55504454U)   /**< "UPDT" in mscratch: booted by the loader */

/**
 * Never returns. Disables interrupts, runs the update protocol on UART v2 (polling, current baud)
 * from data RAM, writes the received image into instruction memory, verifies its CRC-32 and
 * starts it (with MLC_LOADER_BOOT_MAGIC in mscratch). A failed or interrupted transfer leaves the
 * loader waiting for the host to retry.
 */
void mlc_loader_enter(void) __attribute__((noreturn));

#endif /* MLC_LOADER_H */
