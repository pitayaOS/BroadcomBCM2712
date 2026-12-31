//
//  NVMeStubs.c
//  NVMeStubs
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Five functions that Apple's IONVMeFamily links to, in macOS 26.5 (25F71), 26.7.5 (25G450) and 27.3.1 (26C91), and that a kernel for the Raspberry Pi 5 does not have. They belong to the memory
//  protection of Apple's own chips. In that family only the drivers for the SSD controllers inside Apple's chips call them (AppleANS2NVMeController,
//  AppleANS2CGNVMeController, AppleANS2CGv2Controller); IONVMeController, for any NVMe drive and so for the Pi's, never does. But a kernel collection is
//  made only if every name is there. None does the work of the real one: whoever calls it stops the machine and says which it was.
//

#include <libkern/libkern.h>
#include <mach/mach_types.h>

#define STUB(name) uint64_t name(void); uint64_t name(void) { panic("NVMeStubs: " #name " is not there"); }

STUB(nvme_ppl_get_desc)
STUB(pmap_iommu_alloc_contiguous_pages)
STUB(pmap_iommu_init)
STUB(pmap_iommu_ioctl)
STUB(pmap_iommu_map)
