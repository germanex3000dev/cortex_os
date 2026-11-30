/* cortex_os custom EFI bootloader.
 *
 * A real UEFI application (PE32+, EFIAPI entry point) that:
 *   1. reads /kernel.elf and /initrd.tar from the loaded image's volume
 *   2. loads the kernel ELF at a contiguous physical address
 *   3. builds page tables (identity + higher half + HHDM + framebuffer)
 *   4. fills the Limine boot protocol responses the kernel expects
 *   5. exits boot services and jumps to kmain
 */

#include "uefi.h"
#include "limine.h" /* from kernel/ via -Ikernel */

/* ---- constants ---------------------------------------------------------- */

#define MAX_KERNEL_SIZE (16 * 1024 * 1024)
#define MAX_INITRD_SIZE (16 * 1024 * 1024)
#define HHDM_OFFSET 0xFFFF800000000000ULL
#define PAGE_SIZE 4096ULL
#define MAX_MM_ENTRIES 128

/* ---- ELF structures ----------------------------------------------------- */

struct elf64_ehdr {
  uint8_t e_ident[16];
  uint16_t e_type;
  uint16_t e_machine;
  uint32_t e_version;
  uint64_t e_entry;
  uint64_t e_phoff;
  uint64_t e_shoff;
  uint32_t e_flags;
  uint16_t e_ehsize;
  uint16_t e_phentsize;
  uint16_t e_phnum;
  uint16_t e_shentsize;
  uint16_t e_shnum;
  uint16_t e_shstrndx;
};

struct elf64_phdr {
  uint32_t p_type;
  uint32_t p_flags;
  uint64_t p_offset;
  uint64_t p_vaddr;
  uint64_t p_paddr;
  uint64_t p_filesz;
  uint64_t p_memsz;
  uint64_t p_align;
};

#define PT_LOAD 1

/* ---- global state ------------------------------------------------------- */

static EFI_SYSTEM_TABLE *gST;
static EFI_BOOT_SERVICES *gBS;

struct kernel_info {
  uint64_t entry;
  uint64_t phys_base;
  uint64_t virt_base;
  uint64_t image_size;
};

static struct {
  struct kernel_info kernel;
  uint64_t initrd_addr;       /* HHDM virtual address given to kernel */
  uint64_t initrd_size;
  uint64_t fb_phys, fb_size;
  uint64_t fb_width, fb_height, fb_pitch;
  uint16_t fb_bpp;
  uint8_t fb_red_shift, fb_green_shift, fb_blue_shift;
  uint8_t fb_red_size, fb_green_size, fb_blue_size;
  EFI_MEMORY_DESCRIPTOR *mmap;
  uint64_t mmap_size, desc_size;
} g;

/* ---- helpers ------------------------------------------------------------ */

static void memzero(void *p, uint64_t n) {
  uint8_t *b = (uint8_t *)p;
  for (uint64_t i = 0; i < n; i++) b[i] = 0;
}

static void cpymem(void *dst, const void *src, uint64_t n) {
  uint8_t *d = (uint8_t *)dst;
  const uint8_t *s = (const uint8_t *)src;
  for (uint64_t i = 0; i < n; i++) d[i] = s[i];
}

static void efi_puts(const char *s) {
  if (!gST || !gST->ConOut) return;
  CHAR16 buf[256];
  size_t i = 0;
  while (*s && i < 255) buf[i++] = (CHAR16)(unsigned char)*s++;
  buf[i] = 0;
  gST->ConOut->OutputString(gST->ConOut, buf);
}

static void efi_puth(uint64_t v) {
  static const char hx[] = "0123456789ABCDEF";
  char b[19];
  b[0] = '0'; b[1] = 'x';
  for (int i = 0; i < 16; i++) b[2 + i] = hx[(v >> (60 - i * 4)) & 0xF];
  b[18] = 0;
  efi_puts(b);
}

static void efi_panic(const char *msg) {
  efi_puts("EFI PANIC: ");
  efi_puts(msg);
  efi_puts("\r\n");
  __asm__ volatile("cli; hlt");
  for (;;) __asm__ volatile("hlt");
}

static void ascii_to_ucs2(CHAR16 *dst, const char *src) {
  while (*src) *dst++ = (CHAR16)(unsigned char)*src++;
  *dst = 0;
}

/* ---- file I/O ----------------------------------------------------------- */

static uint64_t read_file(EFI_FILE_PROTOCOL *root, const char *path,
                          void *buffer, uint64_t max_size) {
  CHAR16 p16[256];
  ascii_to_ucs2(p16, path);

  EFI_FILE_PROTOCOL *file = NULL;
  EFI_GUID info_id = EFI_FILE_INFO_ID;
  EFI_STATUS ost = root->Open(root, &file, p16, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR(ost) || !file) {
    efi_puts("EFI: cannot open ");
    efi_puts(path);
    efi_puts("\r\n");
    return 0;
  }

  /* Query file info. Some firmware does not support the NULL-buffer size
     query, so allocate a generous buffer up front. */
  UINTN info_size = 512;
  void *info = NULL;
  if (EFI_ERROR(gBS->AllocatePool(EfiLoaderData, info_size, &info))) {
    file->Close(file);
    return 0;
  }
  EFI_STATUS ist = file->GetInfo(file, &info_id, &info_size, info);
  if (EFI_ERROR(ist)) {
    gBS->FreePool(info);
    file->Close(file);
    return 0;
  }
  uint64_t size = ((EFI_FILE_INFO *)info)->FileSize;
  gBS->FreePool(info);
  if (size > max_size) {
    file->Close(file);
    return 0;
  }

  UINTN n = (UINTN)size;
  EFI_STATUS st = file->Read(file, &n, buffer);
  file->Close(file);
  return EFI_ERROR(st) ? 0 : n;
}

/* ---- ELF loader --------------------------------------------------------- */

static bool load_kernel_elf(uint8_t *elf, uint64_t size, struct kernel_info *ki) {
  struct elf64_ehdr *eh = (struct elf64_ehdr *)elf;
  if (size < sizeof(*eh) || eh->e_ident[0] != 0x7F ||
      eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' ||
      eh->e_ident[3] != 'F' || eh->e_ident[4] != 2 ||
      eh->e_machine != 62 || eh->e_phentsize < sizeof(struct elf64_phdr)) {
    efi_puts("EFI: bad or unsupported kernel ELF\r\n");
    return false;
  }

  struct elf64_phdr *ph = (struct elf64_phdr *)(elf + eh->e_phoff);
  uint64_t min_v = ~0ULL, max_v = 0;
  for (uint16_t i = 0; i < eh->e_phnum; i++) {
    if (ph[i].p_type != PT_LOAD || ph[i].p_memsz == 0) continue;
    if (ph[i].p_vaddr < min_v) min_v = ph[i].p_vaddr;
    if (ph[i].p_vaddr + ph[i].p_memsz > max_v)
      max_v = ph[i].p_vaddr + ph[i].p_memsz;
  }
  if (min_v == ~0ULL) {
    efi_puts("EFI: kernel has no loadable segments\r\n");
    return false;
  }

  uint64_t image_size = max_v - min_v;
  uint64_t pages = (image_size + PAGE_SIZE - 1) / PAGE_SIZE;
  EFI_PHYSICAL_ADDRESS base = 0;
  if (EFI_ERROR(gBS->AllocatePages(AllocateAnyPages, EfiLoaderData, pages,
                                   &base))) {
    efi_puts("EFI: cannot allocate kernel image\r\n");
    return false;
  }
  memzero((void *)(uintptr_t)base, image_size);

  for (uint16_t i = 0; i < eh->e_phnum; i++) {
    if (ph[i].p_type != PT_LOAD || ph[i].p_filesz == 0) continue;
    cpymem((void *)(uintptr_t)(base + ph[i].p_vaddr - min_v),
           elf + ph[i].p_offset, ph[i].p_filesz);
  }

  ki->entry = eh->e_entry + (min_v > 0xFFFFFFFF80000000ULL ? 0 : 0);
  ki->phys_base = base;
  ki->virt_base = min_v;
  ki->image_size = image_size;
  return true;
}

/* ---- page tables -------------------------------------------------------- */

static uint64_t pt_alloc(void) {
  EFI_PHYSICAL_ADDRESS p = 0;
  if (EFI_ERROR(gBS->AllocatePages(AllocateAnyPages, EfiLoaderData, 1, &p)))
    efi_panic("OOM in page tables");
  memzero((void *)(uintptr_t)p, PAGE_SIZE);
  return p;
}

/* Map one 2 MiB page into the table rooted at pml4. */
static void map_2m(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
  uint64_t *p4 = (uint64_t *)(uintptr_t)pml4;
  uint64_t i4 = (virt >> 39) & 511;
  uint64_t pdpt = p4[i4] & ~0xFFFULL;
  if (!pdpt) {
    pdpt = pt_alloc();
    p4[i4] = pdpt | 3;
  }
  uint64_t *p3 = (uint64_t *)(uintptr_t)pdpt;
  uint64_t i3 = (virt >> 30) & 511;
  uint64_t pd = p3[i3] & ~0xFFFULL;
  if (!pd) {
    pd = pt_alloc();
    p3[i3] = pd | 3;
  }
  uint64_t *p2 = (uint64_t *)(uintptr_t)pd;
  uint64_t i2 = (virt >> 21) & 511;
  p2[i2] = (phys & ~0x1FFFFFULL) | flags | 0x80; /* PS=1 for 2 MiB */
}

/* Map one 4 KiB page (needed for kernel image whose physical base is only
 * page-aligned, not 2 MiB-aligned). */
static void map_4k(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
  uint64_t *p4 = (uint64_t *)(uintptr_t)pml4;
  uint64_t i4 = (virt >> 39) & 511;
  uint64_t pdpt = p4[i4] & ~0xFFFULL;
  if (!pdpt) { pdpt = pt_alloc(); p4[i4] = pdpt | 3; }
  uint64_t *p3 = (uint64_t *)(uintptr_t)pdpt;
  uint64_t i3 = (virt >> 30) & 511;
  uint64_t pd = p3[i3] & ~0xFFFULL;
  if (!pd) { pd = pt_alloc(); p3[i3] = pd | 3; }
  uint64_t *p2 = (uint64_t *)(uintptr_t)pd;
  uint64_t i2 = (virt >> 21) & 511;
  uint64_t pt = p2[i2] & ~0xFFFULL;
  if (!pt) { pt = pt_alloc(); p2[i2] = pt | 3; }
  uint64_t *p1 = (uint64_t *)(uintptr_t)pt;
  uint64_t i1 = (virt >> 12) & 511;
  p1[i1] = (phys & ~0xFFFULL) | flags;
}

static uint64_t build_pagetables(void) {
  uint64_t pml4 = pt_alloc();

  /* Identity map 0..4 GiB so our own code keeps executing after CR3 load. */
  for (uint64_t v = 0; v < 0x100000000ULL; v += 2 * 1024 * 1024)
    map_2m(pml4, v, v, 3);

  /* Kernel higher half (4 KiB pages: phys_base is only page-aligned). */
  for (uint64_t off = 0; off < g.kernel.image_size; off += PAGE_SIZE)
    map_4k(pml4, g.kernel.virt_base + off, g.kernel.phys_base + off, 3);

  /* HHDM for conventional usable memory. */
  for (uint8_t *p = (uint8_t *)g.mmap; p < (uint8_t *)g.mmap + g.mmap_size;
       p += g.desc_size) {
    EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)p;
    if (!d->NumberOfPages) continue;
    if (d->Type == EfiReservedMemoryType || d->Type == EfiUnusableMemory ||
        d->Type == EfiMemoryMappedIO || d->Type == EfiMemoryMappedIOPortSpace ||
        d->Type == EfiPalCode)
      continue;
    uint64_t base = d->PhysicalStart, len = d->NumberOfPages * PAGE_SIZE;
    for (uint64_t off = 0; off < len; off += 2 * 1024 * 1024)
      map_2m(pml4, HHDM_OFFSET + base + off, base + off, 3);
  }

  /* HHDM for initrd (may live in a type we skipped). */
  for (uint64_t off = 0; off < g.initrd_size; off += 2 * 1024 * 1024) {
    uint64_t phys = g.initrd_addr - HHDM_OFFSET;
    map_2m(pml4, g.initrd_addr + off, phys + off, 3);
  }

  /* Framebuffer via HHDM. */
  if (g.fb_phys && g.fb_size) {
    for (uint64_t off = 0; off < g.fb_size; off += 2 * 1024 * 1024)
      map_2m(pml4, HHDM_OFFSET + g.fb_phys + off, g.fb_phys + off, 3);
  }

  return pml4;
}

/* ---- Limine protocol ---------------------------------------------------- */

/* Response structures (must be static so they survive ExitBootServices).
 * We report their addresses to the kernel as HHDM virtual addresses. */
static struct limine_hhdm_response r_hhdm;
static struct limine_executable_address_response r_exec;
static struct limine_memmap_response r_mm;
static struct limine_memmap_entry mm_storage[MAX_MM_ENTRIES];
static struct limine_memmap_entry *mm_ptrs[MAX_MM_ENTRIES];
static struct limine_module_response r_mod;
static struct limine_file mod_file;
static struct limine_file *mod_ptrs[1];
static char mod_path[] = "/boot/initrd.tar";
static struct limine_framebuffer_response r_fb;
static struct limine_framebuffer fb_entry;
static struct limine_framebuffer *fb_ptrs[1];

/* Convert UEFI memory type to Limine type. */
static uint64_t uefi_to_limine_type(uint32_t t) {
  switch (t) {
  case EfiConventionalMemory: return LIMINE_MEMMAP_USABLE;
  case EfiLoaderCode:
  case EfiLoaderData:
  case EfiBootServicesCode:
  case EfiBootServicesData: return LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE;
  case EfiACPIReclaimMemory: return LIMINE_MEMMAP_ACPI_RECLAIMABLE;
  case EfiACPIMemoryNVS: return LIMINE_MEMMAP_ACPI_NVS;
  case EfiPersistentMemory: return LIMINE_MEMMAP_ACPI_NVS;
  default: return LIMINE_MEMMAP_RESERVED;
  }
}

static void fill_responses(void) {
  /* HHDM */
  memzero(&r_hhdm, sizeof(r_hhdm));
  r_hhdm.offset = HHDM_OFFSET;

  /* Executable address */
  memzero(&r_exec, sizeof(r_exec));
  r_exec.physical_base = g.kernel.phys_base;
  r_exec.virtual_base = g.kernel.virt_base;

  /* Memory map */
  memzero(&r_mm, sizeof(r_mm));
  uint64_t n = 0;
  for (uint8_t *p = (uint8_t *)g.mmap; p < (uint8_t *)g.mmap + g.mmap_size &&
       n < MAX_MM_ENTRIES - 1; p += g.desc_size) {
    EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)p;
    if (!d->NumberOfPages) continue;
    mm_storage[n].base = d->PhysicalStart;
    mm_storage[n].length = d->NumberOfPages * PAGE_SIZE;
    mm_storage[n].type = uefi_to_limine_type(d->Type);
    mm_ptrs[n] = (struct limine_memmap_entry *)(HHDM_OFFSET +
                 (uint64_t)(uintptr_t)&mm_storage[n]);
    n++;
  }
  /* Add framebuffer entry. */
  if (g.fb_phys && g.fb_size) {
    mm_storage[n].base = g.fb_phys;
    mm_storage[n].length = g.fb_size;
    mm_storage[n].type = LIMINE_MEMMAP_FRAMEBUFFER;
    mm_ptrs[n] = (struct limine_memmap_entry *)(HHDM_OFFSET +
                 (uint64_t)(uintptr_t)&mm_storage[n]);
    n++;
  }
  r_mm.entry_count = n;
  r_mm.entries = (struct limine_memmap_entry **)(HHDM_OFFSET +
                 (uint64_t)(uintptr_t)mm_ptrs);

  /* Module */
  memzero(&mod_file, sizeof(mod_file));
  mod_file.address = (void *)g.initrd_addr; /* already HHDM virtual */
  mod_file.size = g.initrd_size;
  mod_file.path = mod_path;
  mod_ptrs[0] = (struct limine_file *)(HHDM_OFFSET +
                (uint64_t)(uintptr_t)&mod_file);
  memzero(&r_mod, sizeof(r_mod));
  r_mod.module_count = 1;
  r_mod.modules = (struct limine_file **)(HHDM_OFFSET +
                  (uint64_t)(uintptr_t)mod_ptrs);

  /* Framebuffer */
  memzero(&fb_entry, sizeof(fb_entry));
  fb_entry.address = (void *)(HHDM_OFFSET + g.fb_phys);
  fb_entry.width = g.fb_width;
  fb_entry.height = g.fb_height;
  fb_entry.pitch = g.fb_pitch;
  fb_entry.bpp = g.fb_bpp;
  fb_entry.memory_model = 1; /* RGB */
  fb_entry.red_mask_size = g.fb_red_size;
  fb_entry.red_mask_shift = g.fb_red_shift;
  fb_entry.green_mask_size = g.fb_green_size;
  fb_entry.green_mask_shift = g.fb_green_shift;
  fb_entry.blue_mask_size = g.fb_blue_size;
  fb_entry.blue_mask_shift = g.fb_blue_shift;
  fb_ptrs[0] = &fb_entry;
  memzero(&r_fb, sizeof(r_fb));
  r_fb.framebuffer_count = 1;
  r_fb.framebuffers = (struct limine_framebuffer **)(HHDM_OFFSET +
                      (uint64_t)(uintptr_t)fb_ptrs);
}

/* Scan the loaded kernel image and patch request structures. */
static void patch_requests(void) {
  uint8_t *img = (uint8_t *)(uintptr_t)g.kernel.phys_base;
  uint64_t size = g.kernel.image_size;
  uint64_t common[2] = {LIMINE_COMMON_MAGIC};

  /* Base revision handshake. */
  uint64_t bm[2] = {0xf9562b2d5c95a6c8ULL, 0x6a7b384944536bdcULL};
  for (uint64_t i = 0; i + 24 <= size; i += 8) {
    uint64_t *p = (uint64_t *)(img + i);
    if (p[0] == bm[0] && p[1] == bm[1]) {
      p[1] = 5;
      p[2] = 0;
      break;
    }
  }

  uint64_t sm[4] = LIMINE_REQUESTS_START_MARKER;
  uint64_t em[2] = LIMINE_REQUESTS_END_MARKER;
  bool active = false;

  uint64_t hhdm_id[4] = LIMINE_HHDM_REQUEST_ID;
  uint64_t exec_id[4] = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID;
  uint64_t mm_id[4] = LIMINE_MEMMAP_REQUEST_ID;
  uint64_t mod_id[4] = LIMINE_MODULE_REQUEST_ID;
  uint64_t fb_id[4] = LIMINE_FRAMEBUFFER_REQUEST_ID;

  for (uint64_t i = 0; i + 40 <= size; i += 8) {
    uint64_t *p = (uint64_t *)(img + i);
    if (p[0] == sm[0] && p[1] == sm[1] && p[2] == sm[2] && p[3] == sm[3]) {
      active = true;
      continue;
    }
    if (p[0] == em[0] && p[1] == em[1]) {
      active = false;
      break;
    }
    if (!active || p[0] != common[0] || p[1] != common[1]) continue;

    uint64_t id2 = p[2], id3 = p[3];
    uint64_t *resp = p + 5; /* response field at offset 40: id[4] + revision */
    if (id2 == hhdm_id[2] && id3 == hhdm_id[3])
      *resp = HHDM_OFFSET + (uint64_t)(uintptr_t)&r_hhdm;
    else if (id2 == exec_id[2] && id3 == exec_id[3])
      *resp = HHDM_OFFSET + (uint64_t)(uintptr_t)&r_exec;
    else if (id2 == mm_id[2] && id3 == mm_id[3])
      *resp = HHDM_OFFSET + (uint64_t)(uintptr_t)&r_mm;
    else if (id2 == mod_id[2] && id3 == mod_id[3])
      *resp = HHDM_OFFSET + (uint64_t)(uintptr_t)&r_mod;
    else if (id2 == fb_id[2] && id3 == fb_id[3])
      *resp = HHDM_OFFSET + (uint64_t)(uintptr_t)&r_fb;
  }
}

/* ---- handoff ------------------------------------------------------------ */

static void jump_to_kernel(uint64_t pml4, uint64_t stack) {
  uint64_t hhdm_rsp = HHDM_OFFSET + stack + 16 * PAGE_SIZE;

  efi_puts("EFI: kernel entry ");
  efi_puth(g.kernel.entry);
  efi_puts(" stack ");
  efi_puth(hhdm_rsp);
  efi_puts("\r\n");

  /* Enter the kernel with IRETQ using the firmware's current GDT segments
   * (CS=0x38, SS=0x30 in OVMF) and a clean RFLAGS. This mirrors the Limine
   * handoff and avoids stale TF/IF state. */
  __asm__ volatile(
      "cli\n\t"
      "cld\n\t"
      "mov %0, %%cr3\n\t"
      "pushq $0x30\n\t"     /* SS: UEFI data segment */
      "mov %1, %%rax\n\t"
      "pushq %%rax\n\t"     /* RSP: HHDM kernel stack */
      "pushq $0x2\n\t"      /* RFLAGS: IF=0, TF=0, DF=0 */
      "pushq $0x38\n\t"     /* CS: UEFI 64-bit code segment */
      "mov %2, %%rax\n\t"
      "pushq %%rax\n\t"     /* RIP: kernel entry */
      "iretq\n\t"
      :
      : "r"(pml4), "r"(hhdm_rsp), "r"(g.kernel.entry)
      : "memory", "rax");
  __builtin_unreachable();
}

/* ---- main --------------------------------------------------------------- */

EFI_STATUS EFIAPI efi_main(void *ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  gST = SystemTable;
  gBS = SystemTable->BootServices;

  efi_puts("\r\nCORTEX_OS custom EFI loader v1.0\r\n");

  /* Loaded image -> device handle -> simple filesystem. */
  EFI_GUID li_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
  EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
  if (EFI_ERROR(gBS->HandleProtocol(ImageHandle, &li_guid, (void **)&li)) ||
      !li)
    efi_panic("loaded image protocol missing");
  EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;
  if (EFI_ERROR(gBS->HandleProtocol(li->DeviceHandle, &fs_guid, (void **)&fs)) ||
      !fs)
    efi_panic("simple filesystem missing");
  EFI_FILE_PROTOCOL *root = NULL;
  if (EFI_ERROR(fs->OpenVolume(fs, &root)) || !root)
    efi_panic("cannot open volume");

  /* Read kernel. */
  void *kernel_buf = NULL;
  if (EFI_ERROR(gBS->AllocatePool(EfiLoaderData, MAX_KERNEL_SIZE, &kernel_buf)))
    efi_panic("kernel buffer OOM");
  uint64_t kernel_size = read_file(root, "\\kernel.elf", kernel_buf, MAX_KERNEL_SIZE);
  if (!kernel_size) efi_panic("cannot read kernel.elf");
  efi_puts("EFI: kernel.elf size ");
  efi_puth(kernel_size);
  efi_puts("\r\n");

  /* Read initrd. */
  void *initrd_buf = NULL;
  if (EFI_ERROR(gBS->AllocatePool(EfiLoaderData, MAX_INITRD_SIZE, &initrd_buf)))
    efi_panic("initrd buffer OOM");
  uint64_t initrd_size = read_file(root, "\\initrd.tar", initrd_buf, MAX_INITRD_SIZE);
  efi_puts("EFI: initrd.tar size ");
  efi_puth(initrd_size);
  efi_puts("\r\n");

  /* Load kernel ELF. */
  if (!load_kernel_elf(kernel_buf, kernel_size, &g.kernel))
    efi_panic("kernel ELF load failed");

  /* Get GOP framebuffer (current mode). */
  EFI_GUID gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
  if (!EFI_ERROR(gBS->LocateProtocol(&gop_guid, NULL, (void **)&gop)) && gop &&
      gop->Mode && gop->Mode->Info) {
    EFI_GRAPHICS_OUTPUT_MODE_INFO *mi = gop->Mode->Info;
    g.fb_phys = gop->Mode->FrameBufferBase;
    g.fb_size = gop->Mode->FrameBufferSize;
    g.fb_width = mi->HorizontalResolution;
    g.fb_height = mi->VerticalResolution;
    g.fb_pitch = mi->PixelsPerScanLine * 4;
    g.fb_bpp = 32;
    /* Assume BGRA (most firmware default); QEMU OVMF uses this. */
    g.fb_red_shift = 16;
    g.fb_green_shift = 8;
    g.fb_blue_shift = 0;
    g.fb_red_size = g.fb_green_size = g.fb_blue_size = 8;
    efi_puts("EFI: GOP framebuffer ");
    efi_puth(g.fb_width);
    efi_puts(" x ");
    efi_puth(g.fb_height);
    efi_puts("\r\n");
  } else {
    efi_panic("no usable graphics output protocol");
  }

  /* Get memory map. */
  UINTN mm_size = 0, desc_size = 0;
  uint32_t desc_ver = 0;
  UINTN key = 0;
  if (gBS->GetMemoryMap(&mm_size, NULL, &key, &desc_size, &desc_ver) !=
      EFI_BUFFER_TOO_SMALL)
    efi_panic("GetMemoryMap size query failed");
  /* The allocation below can grow the map,
   * so pass the real buffer size, not the size reported by the query. */
  mm_size += 8192;
  const UINTN mm_buf_size = mm_size;
  if (EFI_ERROR(gBS->AllocatePool(EfiLoaderData, mm_buf_size, (void **)&g.mmap)))
    efi_panic("memory map buffer OOM");
  if (EFI_ERROR(gBS->GetMemoryMap(&mm_size, g.mmap, &key, &desc_size, &desc_ver)))
    efi_panic("GetMemoryMap failed");
  g.mmap_size = mm_size;
  g.desc_size = desc_size;

  /* Initrd address given to kernel is HHDM virtual. */
  g.initrd_addr = HHDM_OFFSET + (uint64_t)(uintptr_t)initrd_buf;
  g.initrd_size = initrd_size;

  /* Allocate the kernel stack BEFORE ExitBootServices (boot services
   * allocation is invalid after exiting). */
  EFI_PHYSICAL_ADDRESS kernel_stack = 0;
  if (EFI_ERROR(gBS->AllocatePages(AllocateAnyPages, EfiLoaderData, 16,
                                   &kernel_stack)))
    efi_panic("OOM kernel stack");

  /* Build page tables and fill protocol responses. */
  uint64_t pml4 = build_pagetables();
  fill_responses();
  patch_requests();

  /* Exit boot services. The map key changes with every allocation, so
   * refresh the map immediately before exiting. */
  bool exited = false;
  for (int attempt = 0; attempt < 8; attempt++) {
    UINTN ebs_size = mm_buf_size;
    key = 0;
    if (EFI_ERROR(gBS->GetMemoryMap(&ebs_size, g.mmap, &key, &desc_size,
                                    &desc_ver)))
      continue;
    if (!EFI_ERROR(gBS->ExitBootServices(ImageHandle, key))) {
      exited = true;
      break;
    }
  }
  if (!exited)
    efi_panic("ExitBootServices failed");

  jump_to_kernel(pml4, kernel_stack);
  return EFI_SUCCESS;
}
