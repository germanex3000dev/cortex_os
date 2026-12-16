#ifndef VMM_H
#define VMM_H

#include <stdint.h>

struct limine_memmap_response;
struct limine_executable_address_response;

/* Page-table entry flags. */
#define PTE_PRESENT   (1ULL << 0)
#define PTE_WRITABLE  (1ULL << 1)
#define PTE_USER      (1ULL << 2)
#define PTE_ACCESSED  (1ULL << 5) /* hardware-managed */
#define PTE_DIRTY     (1ULL << 6) /* hardware-managed */
#define PTE_HUGE      (1ULL << 7)
#define PTE_COW       (1ULL << 9) /* software-only copy-on-write marker */
#define PTE_NX        (1ULL << 63) /* only valid when EFER.NXE is set */
#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ULL

#define PAGE_SIZE    4096ULL
#define PAGE_SIZE_2M (1ULL << 21)
#define PAGE_SIZE_1G (1ULL << 30)

/* User-space virtual addresses live in the lower half:
 * 0x0000000000000000 .. 0x00007FFFFFFFFFFF (PML4 indexes 0-255).
 * Addresses >= USER_VMA_LIMIT are kernel space. */
#define USER_VMA_LIMIT 0x0000800000000000ULL

#define VMM_OK            0
#define VMM_ERR_INVALID   (-1)
#define VMM_ERR_NOMEM     (-2)
#define VMM_ERR_HUGE      (-3)
#define VMM_ERR_NO_HHDM   (-4)
#define VMM_ERR_NOT_MAPPED (-5)

void vmm_init(uint64_t hhdm_offset);

/* Allocate and zero one page-table page through the HHDM. Returns its
 * physical address, or 0 on failure. */
uint64_t vmm_create_pml4(void);

/* Map/unmap/dump within an arbitrary page table (given as a physical PML4
 * address). These do not depend on the current CR3. */
int vmm_map_in(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);
int vmm_unmap_in(uint64_t pml4_phys, uint64_t virt);
void vmm_dump_in(uint64_t pml4_phys, uint64_t virt);

/* Like vmm_map_in, but sets PTE_USER on every level of the walk (PML4E,
 * PDPTE, PDE and PTE) so the page is reachable from ring 3.  Kernel
 * mappings made with vmm_map_in never get PTE_USER. */
int vmm_map_user_in(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);

/* Convenience wrappers that operate on the page table currently loaded in CR3. */
int vmm_map(uint64_t virt, uint64_t phys, uint64_t flags);
int vmm_unmap(uint64_t virt);
void vmm_dump(uint64_t virt);

/* Change leaf permission bits (WRITABLE/USER/NX/COW) of an existing 4 KiB
 * mapping.  PTE_PRESENT is implicit; the page must already be mapped.
 * Huge pages are split automatically down to 4 KiB entries. */
int vmm_protect_in(uint64_t pml4_phys, uint64_t virt, uint64_t flags);
int vmm_protect(uint64_t virt, uint64_t flags);

/* Map a 2 MiB or 1 GiB huge page.  `virt` and `phys` must be aligned to
 * page_size and the target leaf must not already be present. */
int vmm_map_huge_in(uint64_t pml4_phys, uint64_t virt, uint64_t phys,
                    uint64_t flags, uint64_t page_size);
int vmm_map_huge(uint64_t virt, uint64_t phys, uint64_t flags,
                 uint64_t page_size);

/* Split huge mappings along the path to `virt` so the address is backed by
 * a 4 KiB leaf.  Returns VMM_OK if the mapping was already 4 KiB or was
 * split, VMM_ERR_NOT_MAPPED if `virt` is not mapped. */
int vmm_split_huge_in(uint64_t pml4_phys, uint64_t virt);
int vmm_split_huge(uint64_t virt);

/* Clear the hardware-managed accessed/dirty bits for the mapping at `virt`. */
int vmm_clear_ad_in(uint64_t pml4_phys, uint64_t virt);
int vmm_clear_ad(uint64_t virt);

/* Break a copy-on-write mapping: allocate a private copy if the frame is
 * shared, then make the page writable.  Returns the resulting physical page
 * address, or 0 on failure / if the address is not mapped. */
uint64_t vmm_break_cow_in(uint64_t pml4_phys, uint64_t virt);
uint64_t vmm_break_cow(uint64_t virt);

/* HHDM offset captured by vmm_init/vmm_kernel_init (0 before init). */
uint64_t vmm_get_hhdm(void);

/* Translate a virtual address through an arbitrary page table (physical PML4
 * address) or, for vmm_translate(), through the tables currently in CR3.
 * On success returns VMM_OK, writes the physical address to *phys_out and the
 * raw leaf PTE (huge-page entries included) to *flags_out (may be NULL). */
int vmm_translate_in(uint64_t pml4_phys, uint64_t virt, uint64_t *phys_out,
                     uint64_t *flags_out);
int vmm_translate(uint64_t virt, uint64_t *phys_out, uint64_t *flags_out);

/* Build the kernel's own PML4 and return its physical address. */
uint64_t vmm_kernel_init(uint64_t hhdm_offset,
                         struct limine_memmap_response *mm,
                         struct limine_executable_address_response *exec_addr);

/* Create a new user address space: allocate a PML4, zero the user half
 * (indexes 0-255), and shallow-copy the kernel half (indexes 256-511) from
 * the current CR3 page table.  Returns the new PML4 physical address, or 0
 * on failure.  The caller must ensure all kernel-half PML4 entries are
 * populated before calling (vmm_kernel_init does this). */
uint64_t vmm_create_address_space(void);

/* Destroy a user address space: free every user-half page and table
 * (PML4 indexes 0-255 only), then free the PML4 itself.  Never frees
 * anything reachable from entries 256-511 (shared with the kernel). */
void vmm_destroy_address_space(uint64_t pml4_phys);

/* Section boundaries exported by the linker script. Used to map the kernel
 * image with the correct per-section permissions. */
extern char __text_start[];
extern char __text_end[];
extern char __rodata_start[];
extern char __rodata_end[];
extern char __data_start[];
extern char __data_end[];

#endif
