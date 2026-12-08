## 2026-11-28 update: branch `winvirt-uefi-varstore` (likely root cause of "no PCI config writes")

- EDK2's FdtPciHostBridgeLib never reads `interrupt-map`; the DT's reg/bus-range/ranges already pass its checks. So the interrupt-map commits could not have fixed BAR assignment.
- EDK2 only enumerates PCI in BDS (PlatformBootManager connects the root bridges). No config writes at all = firmware never reached BDS.
- winvirt had no `cfi-flash` node / second flash bank. ArmVirtQemu's FdtNorFlashQemuLib then returns EFI_NOT_FOUND, VirtNorFlashDxe never installs, the variable services never come up, and DXE stops before BDS.
- Fix: `devices/cfi_flash.c` (pflash_cfi01-style Intel command set, bank-width 4, 256 KB blocks, in-memory, starts erased) at 0x04000000 (64 MB) + `flash@4000000` DT node. Wired in winvirt.c/h, Makefile.
- Also: pcie.c logs the first 64 config reads unconditionally; cfi_flash.c logs its first 48 commands ("nvflash:").
- Next: in henge.log look for "nvflash: command" lines, then "pci 0:..: read" lines, then BAR writes. If nvflash never gets commands, check the DT node. If MMIO reads of the flash fault, the emulator's slow path may not handle the load form EDK2 uses (LDP/SIMD) on MMIO.
- Later: persist the variable store to a file; NVMe; HID keyboard + tablet.

# NEXT_SESSION_SUMMARY.md — Lintel (Windows 11 ARM64 on iPhone/iPad)

_Updated 2026-11-28. Written for a fresh AI session with no prior history._

## Project

- **Repo:** `wicv81-sketch/Lintel` (branch `main`). It is based on Leviidev/Henge (GPL-2.0-or-later) plus fixes from community forks.
- **Goal:** turn Henge's arm64→arm64 JIT emulator (no hypervisor, no QEMU) into a Windows 11 ARM64 emulator. That means real UEFI boot, installing Windows from the user's own ISO, and a persistent disk, input, display and networking.
- **macOS support** is being dropped. The Mac tabs are hidden in the app.

## Completed work (whole project, from git history)

- **New board `winvirt`**, using QEMU's `virt` memory map:
  - `devices/winvirt.c` and `winvirt.h`
  - `devices/winvirt_dtb.c`: the device tree that EDK2 reads at the start of RAM, with x0 = DTB at reset
  - `devices/winvirt_acpi.c`: FACS, DSDT, FADT, MADT, GTDT, MCFG, SPCR, XSDT and the RSDP, handed over through the fw_cfg table-loader
  - `devices/fwcfg.c`, including a fix for the byte order of the data port
  - `devices/ramfb.c`: framebuffer shown in the Lintel tab
- **Firmware:** CI downloads EDK2 `QEMU_EFI.fd` and bundles it. It now fetches the **DEBUG** build, whose `DEBUG()`/`ASSERT()` output goes to the PL011 serial port, which lands in `henge.log`.
- **App:** Lintel home screen (CPU/RAM settings), an ISO/disk picker, and a path through `henge_vm_boot_windows` → `HvVmConfig.disk` → virtio-blk on PCIe.
- **Bring-up logging:**
  - guest heartbeat every 4 s, for 8 minutes
  - ramfb checksum
  - first-fault register dump
  - fw_cfg selects
  - temporary unconditional PCI BAR/command, virtio-status and BAR-miss tracing in `devices/pcie.c` and `devices/virtio.c`
- **This session:**
  - Found and fixed (committed in 92e8341) a PCIe INTx routing disagreement:
    - `pcie.c` raised slot s on SPI base+s
    - the ACPI `_PRT` used base+(s&3)
    - the DT `interrupt-map` used base+((1+s)&3)
  - The fix adds `HvPcie.swizzle`, which defaults to 0 so vmapple is unchanged. winvirt sets it to 1, and the DT now uses s&3.
  - Patch: `0001-winvirt-pcie-intx-routing.patch`, which applies cleanly with `git apply -p1`.

## Files changed

Committed in 92e8341 (untested, not built):

- `devices/pcie.h`
- `devices/pcie.c`
- `devices/winvirt.c`
- `devices/winvirt_dtb.c`
- `devices/winvirt_acpi.c` (comment only)

## Current state

### Works (according to earlier commit messages)

- EDK2 runs on the winvirt board.
- The firmware's serial text reaches the log.
- ramfb is configured.

### Does not work

- PCI resource allocation: BARs end up at address 0.
- An earlier build with BAR-write tracing logged **no PCI config writes at all**. After that, the DT interrupt-map was added. Whether it changed anything is unconfirmed.
- Because of that, xHCI and virtio-blk aren't usable, and nothing boots from the disk.

### Not started

- NVMe
- USB HID keyboard, tablet and touch (xhci.c still presents Apple's Magic Trackpad)
- networking
- TPM
- persistence testing

### Important for later

- Windows has **no inbox virtio drivers**. UEFI can load the installer from virtio-blk, but WinPE will then lose the disk.
- Plan to add **NVMe** (inbox `stornvme`), or USB mass storage on xHCI, for the ISO and the system disk.

## Testing (honest)

- This session: built nothing and ran nothing (no Mac, no CI access). The only check was that the patch applies cleanly to the current `main` files.
- The CI workflow `.github/workflows/build-henge.yml` runs on manual dispatch only (Actions → Build Henge IPA → Run workflow) and publishes a pre-release IPA.

### Checklist

| # | Milestone | Status |
|---|---|---|
| 1 | Repo exists | ✅ `wicv81-sketch/Lintel`, created by the user |
| 2 | Project builds | ⚠️ CI compiled earlier commits; this patch has not been built |
| 3 | UEFI screen | ⚠️ Firmware runs and prints over serial; the on-screen boot menu is unconfirmed |
| 4–12 | Installer, storage, install, desktop, input, touch, graphics, networking, persistence | ⬜ Not reached |

## Blockers

1. GitHub write access now works (commit 92e8341). The first push attempt this session got a 403, but the retry succeeded.
2. **No Mac/Xcode** in the agent environment. Builds go through CI, and testing happens on the device.
3. **The PCI BAR-at-0 cause is unknown.** It needs the DEBUG-firmware `henge.log` from a device run.

## Next session

**Do first:** check whether there's a newer `henge.log` from a DEBUG-firmware build. Grep it for these lines:

- `ProcessPciHost`
- `PciHostBridge`
- `PciBus`
- `Resource`
- `Out of resource`
- `ASSERT`
- `MMIO32 space empty`
- `failed to discover PCI host bridge`

**Top 3 actions:**

1. Run CI (Actions → Build Henge IPA) on 92e8341 or later and confirm it compiles.
2. Diagnose BAR-at-0 from the DEBUG log.
   - If FdtPciHostBridgeLib rejected the node, compare `/pcie` in `devices/winvirt_dtb.c` with QEMU's `hw/arm/virt.c create_pcie()`. Consider adding the I/O range and a 64-bit MMIO window the way QEMU does.
   - If PciBus ran but allocation failed, look at the aperture and GCD messages.
3. Once BARs are assigned: add an NVMe controller (`devices/nvme.c`, modelled on the BAR/INTx use in `devices/virtio_blk.c`) for the installer ISO and the system disk. Then replace the Magic Trackpad HID with a standard keyboard and absolute tablet in `devices/xhci.c`.

**Files to inspect:**

- `devices/pcie.c`
- `devices/winvirt_dtb.c`
- `devices/winvirt.c`
- `devices/virtio.c` (64-bit BAR 0x4000, caps at 0x40–0x70)
- `devices/xhci.c` (64-bit BAR 0x4000, slot 1)
- `host/vm.c` (boot path and heartbeat)
- `ios/Henge/LintelView.swift`

**Already tried, don't repeat:**

- Forking Leviidev/Henge through the API (403). Lintel already exists, so don't fork.
- Assuming xHCI enumeration worked. It was never confirmed.
- Adding the DT interrupt-map was tried as the BAR fix, but its effect is unconfirmed. Check the log before changing it again.
