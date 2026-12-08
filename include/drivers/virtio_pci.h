/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * virtio devices over PCI (drivers/virtio_pci/virtio_pci.c): the modern transport of
 * OASIS "Virtual I/O Device (VIRTIO) Version 1.2", section 4.1, as on QEMU/KVM, Proxmox
 * and similar hosts. Block devices so far; requests go through virtio_blk_rw.
 */

#ifndef OS001_DRIVERS_VIRTIO_PCI_H
#define OS001_DRIVERS_VIRTIO_PCI_H

#include "drivers/pci.h"
#include "drivers/virtio.h"
#include "types.h"

#ifndef __ASSEMBLY__

#define PCI_VENDOR_VIRTIO 0x1af4u

/* Whether pci is a virtio block device: modern (0x1042) or transitional (0x1001). */
bool virtio_pci_is_blk(const struct pci_dev *pci);

/*
 * Set up the virtio block device pci through its modern interface: its virtio
 * capabilities found and checked against its BARs (mapped with map), the device reset,
 * VERSION_1 negotiated, its request queue set up and its capacity read. Fills *blk for
 * virtio_blk_rw. Returns 0, or -1 with a reason in *why.
 */
int virtio_pci_blk_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size),
			 struct virtio_blk *blk, const char **why);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_VIRTIO_PCI_H */
