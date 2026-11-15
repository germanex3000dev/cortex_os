#ifndef VMM_H
#define VMM_H

#include <stdint.h>

#define PTE_PRESENT   (1ULL << 0)
#define PTE_WRITABLE  (1ULL << 1)
#define PTE_USER      (1ULL << 2)
#define PTE_HUGE      (1ULL << 7)
#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ULL

#define VMM_OK          0
#define VMM_ERR_INVALID (-1)
#define VMM_ERR_NOMEM   (-2)
#define VMM_ERR_HUGE    (-3)
#define VMM_ERR_NO_HHDM (-4)

void vmm_init(uint64_t hhdm_offset);
int vmm_map(uint64_t virt, uint64_t phys, uint64_t flags);
void vmm_dump(uint64_t virt);

#endif
