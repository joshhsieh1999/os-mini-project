#ifndef ZEN_MMU_H
#define ZEN_MMU_H

#include "zen/types.h"
#include "zen/config.h"

/* ── Page Table Entry ── */
typedef uint32_t zen_pte_t;

#define ZEN_PTE_PRESENT       (1U << 0)
#define ZEN_PTE_ACCESSED      (1U << 1)
#define ZEN_PTE_DIRTY         (1U << 2)
#define ZEN_PTE_FRAME_SHIFT   12
#define ZEN_PTE_FRAME_MASK    0xFFFFF000U

static inline uint32_t pte_get_frame(zen_pte_t pte)
{
    return (pte & ZEN_PTE_FRAME_MASK) >> ZEN_PTE_FRAME_SHIFT;
}

static inline zen_pte_t pte_make(uint32_t frame, uint32_t flags)
{
    return (frame << ZEN_PTE_FRAME_SHIFT) | flags;
}

/* Single-level page table: 256 entries = 1 MiB virtual space */
#define ZEN_PT_ENTRIES  256U
#define ZEN_PT_SIZE     (ZEN_PT_ENTRIES * sizeof(zen_pte_t))

/* ── Frame Allocator ── */
void     mmu_init(void);
void     mmu_shutdown(void);
uint32_t mmu_frame_alloc(void);
void     mmu_frame_free(uint32_t frame);
uint32_t mmu_free_frame_count(void);

/* ── Per-Process Page Table ── */
zen_paddr_t mmu_create_page_table(void);
void        mmu_destroy_page_table(zen_paddr_t pt_base);
uint32_t    mmu_map_page(zen_paddr_t pt_base, uint32_t vpage);
void        mmu_unmap_page(zen_paddr_t pt_base, uint32_t vpage);
zen_paddr_t mmu_translate(zen_paddr_t pt_base, zen_addr_t vaddr);

/* ── Simulated sbrk ── */
zen_addr_t mmu_sbrk(zen_paddr_t pt_base, zen_addr_t *brk, int32_t increment);

#endif /* ZEN_MMU_H */
