#ifndef HENGEVM_CFI_FLASH_H
#define HENGEVM_CFI_FLASH_H

#include <stdint.h>

#include "machine.h"

/* A NOR flash bank in the shape QEMU virt gives EDK2 (pflash_cfi01): Intel/Sharp command set, a 32-bit bank of
   two x16 chips, 256 KB erase blocks. ArmVirtQemu keeps its UEFI variables (and fault-tolerant-write areas) in
   it. Contents live in memory only: they start erased on every run. */
#define HV_CFI_BLOCK_SIZE 0x40000u

typedef struct HvCfiFlash {
    HvMachine *m;
    uint64_t pa, size;
    uint8_t *inv;       /* the contents with every bit inverted: untouched anonymous pages (0) read as erased (0xff) */
    int mode;
    uint8_t status;
    int buf_count_next; /* buffered program: the next write is the word count */
    uint32_t buf_left;  /* buffered program: 32-bit words still to come */
    int logged;
} HvCfiFlash;

HvCfiFlash *hv_cfi_flash_create(HvMachine *m, uint64_t pa, uint64_t size);
void hv_cfi_flash_destroy(HvCfiFlash *f);

#endif
