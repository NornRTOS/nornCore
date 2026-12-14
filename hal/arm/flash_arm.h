#ifndef FLASH_ARM_INCLUDED
#define FLASH_ARM_INCLUDED
/**
 * @file flash_arm.h
 * hal/arm/flash.c for hal/arm/ota.c: the whole chip by flash storage offset, through the
 * same SRAM routine as hal/flash.h's area (one page or one sector per critical section,
 * the other core parked in SMP builds). Not an application API; hal_flashInit() first.
 */
#include <stdint.h>
#include <stdbool.h>

bool flashArm_ready(void);                                  /**< hal_flashInit succeeded */
void flashArm_eraseSector(uint32_t storage);                /**< the 4 KB sector holding this offset */
void flashArm_programPage(uint32_t storage, const uint8_t *data);   /**< 256 bytes at a page boundary */

#endif  /* FLASH_ARM_INCLUDED */
