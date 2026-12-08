#include "cfi_flash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

/* See cfi_flash.h. UNTESTED. The command set as QEMU's pflash_cfi01 serves it to EDK2's VirtNorFlashDxe:
   every command goes to both x16 chips at once (cmd << 16 | cmd) and status comes back the same way
   (0x00800080: both ready). Nothing here is ever busy, locked or failing. */

enum { MODE_ARRAY, MODE_STATUS, MODE_ID, MODE_CFI, MODE_ERASE, MODE_PROGRAM, MODE_BUFFER, MODE_LOCK };

#define SR_READY     0x80u
#define SR_ERASE_ERR 0x20u
#define SR_PROG_ERR  0x10u

static uint64_t both(uint16_t v) { return (uint64_t)v << 16 | v; }
static uint64_t mask(unsigned size) { return size >= 8 ? ~0ull : (1ull << (size * 8)) - 1; }

/* One chip's CFI query table, by its word address. */
static uint16_t cfi_query(const HvCfiFlash *f, uint32_t w) {
    uint64_t chip = f->size / 2, blocks = f->size / HV_CFI_BLOCK_SIZE;
    unsigned log2 = 0;
    while ((1ull << log2) < chip) log2++;
    switch (w) {
    case 0x10: return 'Q';
    case 0x11: return 'R';
    case 0x12: return 'Y';
    case 0x13: return 0x01; /* primary command set: Intel/Sharp extended */
    case 0x15: return 0x31; /* its extended table, below */
    case 0x1b: return 0x45; /* Vcc min and max, as QEMU */
    case 0x1c: return 0x55;
    case 0x1f: return 0x07; /* typical timeouts: word program, buffer program (2^n us), block erase (2^n ms) */
    case 0x20: return 0x07;
    case 0x21: return 0x0a;
    case 0x23: case 0x24: case 0x25: return 0x04; /* the maximums, 2^n times those */
    case 0x27: return (uint16_t)log2; /* chip size, 2^n bytes */
    case 0x28: return 0x01; /* x16 */
    case 0x2a: return 0x0a; /* 1 KB write buffer per chip */
    case 0x2c: return 0x01; /* one erase region */
    case 0x2d: return (uint16_t)((blocks - 1) & 0xff);
    case 0x2e: return (uint16_t)((blocks - 1) >> 8);
    case 0x2f: return (uint16_t)(((HV_CFI_BLOCK_SIZE / 2) >> 8) & 0xff); /* block size per chip, in 256 bytes */
    case 0x30: return (uint16_t)((HV_CFI_BLOCK_SIZE / 2) >> 16);
    case 0x31: return 'P';
    case 0x32: return 'R';
    case 0x33: return 'I';
    case 0x34: return '1';
    case 0x35: return '0';
    default: return 0;
    }
}

static uint64_t flash_read(void *opaque, uint64_t off, unsigned size) {
    HvCfiFlash *f = opaque;
    if (size > 8) size = 8;
    if (off >= f->size) return 0;
    uint64_t v = 0;
    switch (f->mode) {
    case MODE_ARRAY:
        memcpy(&v, f->inv + off, off + size <= f->size ? size : (size_t)(f->size - off));
        return ~v & mask(size);
    case MODE_ID: {
        uint32_t w = (uint32_t)((off % HV_CFI_BLOCK_SIZE) >> 2);
        v = both(w == 0 ? 0x89 : w == 1 ? 0x18 : 0); /* Intel, device 0x18 as QEMU; word 2 = the block's lock status: unlocked */
        break;
    }
    case MODE_CFI: v = both(cfi_query(f, (uint32_t)(off >> 2))); break;
    default: v = both(f->status); break;
    }
    if (size == 8) v |= v << 32;
    return v & mask(size);
}

/* NOR programming only takes bits from 1 to 0. */
static void program(HvCfiFlash *f, uint64_t off, uint64_t v, unsigned size) {
    for (unsigned i = 0; i < size && off + i < f->size; i++) f->inv[off + i] |= (uint8_t)~(v >> (8 * i));
}

static void flash_write(void *opaque, uint64_t off, uint64_t v, unsigned size) {
    HvCfiFlash *f = opaque;
    if (size > 8) size = 8;
    if (off >= f->size) return;
    uint8_t cmd = (uint8_t)v;
    switch (f->mode) {
    case MODE_PROGRAM:
        program(f, off, v, size);
        f->mode = MODE_STATUS;
        return;
    case MODE_ERASE:
        if (cmd == 0xd0) memset(f->inv + (off & ~(uint64_t)(HV_CFI_BLOCK_SIZE - 1)), 0, HV_CFI_BLOCK_SIZE);
        else f->status |= SR_ERASE_ERR | SR_PROG_ERR; /* command sequence error */
        f->mode = MODE_STATUS;
        return;
    case MODE_LOCK: /* 0x01 lock, 0xd0 unlock, 0x2f lock-down: blocks here are never locked */
        f->mode = MODE_STATUS;
        return;
    case MODE_BUFFER:
        if (f->buf_count_next) {
            f->buf_left = (uint32_t)(v & 0xffff) + 1;
            f->buf_count_next = 0;
            return;
        }
        if (f->buf_left) {
            program(f, off, v, size);
            uint32_t words = size >= 4 ? size / 4 : 1;
            f->buf_left = words >= f->buf_left ? 0 : f->buf_left - words;
            return;
        }
        if (cmd != 0xd0) f->status |= SR_PROG_ERR;
        f->mode = MODE_STATUS;
        return;
    default: break;
    }
    if (f->logged < 48) { /* temporary: shows EDK2 found the bank and drives it */
        f->logged++;
        fprintf(stderr, "nvflash: command %#x at +%#llx\n", cmd, (unsigned long long)off);
    }
    switch (cmd) {
    case 0xff: case 0xf0: f->mode = MODE_ARRAY; break;
    case 0x70: f->mode = MODE_STATUS; break;
    case 0x50: f->status = SR_READY; break;
    case 0x90: f->mode = MODE_ID; break;
    case 0x98: f->mode = MODE_CFI; break;
    case 0x20: f->mode = MODE_ERASE; break;
    case 0x10: case 0x40: f->mode = MODE_PROGRAM; break;
    case 0xe8: f->mode = MODE_BUFFER; f->buf_count_next = 1; f->buf_left = 0; break;
    case 0x60: f->mode = MODE_LOCK; break;
    case 0xd0: case 0xb0: break; /* resume, suspend: nothing is ever in progress */
    default: f->mode = MODE_ARRAY; break;
    }
}

HvCfiFlash *hv_cfi_flash_create(HvMachine *m, uint64_t pa, uint64_t size) {
    HvCfiFlash *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->inv = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (f->inv == MAP_FAILED) { free(f); return NULL; }
    f->m = m;
    f->pa = pa;
    f->size = size;
    f->mode = MODE_ARRAY;
    f->status = SR_READY;
    hv_machine_add_mmio(m, pa, size, f, flash_read, flash_write, "cfi-flash");
    fprintf(stderr, "nvflash: %llu MB of CFI flash at %#llx for the UEFI variables (starts erased each run)\n",
            (unsigned long long)(size >> 20), (unsigned long long)pa);
    return f;
}

void hv_cfi_flash_destroy(HvCfiFlash *f) {
    if (!f) return;
    munmap(f->inv, f->size);
    free(f);
}
