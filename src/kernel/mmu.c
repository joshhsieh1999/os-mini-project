#include "zen/mmu.h"
#include "zen/hal.h"
#include "zen/errno.h"
#include "zen/kernel.h"
#include <string.h>

/* Bitmap: 1 bit per frame. Bit set = allocated. */
static uint8_t g_frame_bitmap[ZEN_TOTAL_FRAMES / 8];

/* Frames 0..g_reserved-1 are pre-allocated */
static uint32_t g_reserved_frames = 0;

/* ── Bitmap helpers ── */

static bool frame_is_set(uint32_t frame)
{
    return (g_frame_bitmap[frame / 8] & (1U << (frame % 8))) != 0;
}

static void frame_set(uint32_t frame)
{
    g_frame_bitmap[frame / 8] |= (uint8_t)(1U << (frame % 8));
}

static void frame_clear(uint32_t frame)
{
    g_frame_bitmap[frame / 8] &= (uint8_t)~(1U << (frame % 8));
}

/* ── Frame Allocator ── */

void mmu_init(void)
{
    memset(g_frame_bitmap, 0, sizeof(g_frame_bitmap));

    /* Reserve frame 0 (NULL guard) and frames 1-3 for kernel metadata */
    g_reserved_frames = 4;
    for (uint32_t i = 0; i < g_reserved_frames; i++) {
        frame_set(i);
    }
}

void mmu_shutdown(void)
{
    /* Nothing to free — all memory lives in the HAL RAM block */
}

uint32_t mmu_frame_alloc(void)
{
    for (uint32_t i = g_reserved_frames; i < ZEN_TOTAL_FRAMES; i++) {
        if (!frame_is_set(i)) {
            frame_set(i);
            /* Zero the frame */
            zen_paddr_t paddr = i * ZEN_PAGE_SIZE;
            void *ptr = hal_ram_ptr(paddr);
            if (ptr) {
                memset(ptr, 0, ZEN_PAGE_SIZE);
            }
            return i;
        }
    }
    return 0; /* Frame 0 is never allocatable = failure */
}

void mmu_frame_free(uint32_t frame)
{
    if (frame >= g_reserved_frames && frame < ZEN_TOTAL_FRAMES) {
        frame_clear(frame);
    }
}

uint32_t mmu_free_frame_count(void)
{
    uint32_t count = 0;
    for (uint32_t i = g_reserved_frames; i < ZEN_TOTAL_FRAMES; i++) {
        if (!frame_is_set(i)) {
            count++;
        }
    }
    return count;
}

/* ── Page Table Operations ── */

zen_paddr_t mmu_create_page_table(void)
{
    uint32_t frame = mmu_frame_alloc();
    if (frame == 0) {
        return 0;
    }
    /* Frame was already zeroed by mmu_frame_alloc (all PTEs not-present) */
    return frame * ZEN_PAGE_SIZE;
}

void mmu_destroy_page_table(zen_paddr_t pt_base)
{
    if (pt_base == 0) {
        return;
    }

    /* Free all mapped frames */
    for (uint32_t i = 0; i < ZEN_PT_ENTRIES; i++) {
        zen_pte_t pte = 0;
        hal_ram_read(&pte, pt_base + i * sizeof(zen_pte_t), sizeof(pte));
        if (pte & ZEN_PTE_PRESENT) {
            uint32_t frame = pte_get_frame(pte);
            mmu_frame_free(frame);
        }
    }

    /* Free the page table frame itself */
    uint32_t pt_frame = (uint32_t)(pt_base / ZEN_PAGE_SIZE);
    mmu_frame_free(pt_frame);
}

uint32_t mmu_map_page(zen_paddr_t pt_base, uint32_t vpage)
{
    if (vpage >= ZEN_PT_ENTRIES || pt_base == 0) {
        return 0;
    }

    /* Allocate a physical frame */
    uint32_t frame = mmu_frame_alloc();
    if (frame == 0) {
        return 0;
    }

    /* Write PTE */
    zen_pte_t pte = pte_make(frame, ZEN_PTE_PRESENT);
    hal_ram_write(pt_base + vpage * sizeof(zen_pte_t), &pte, sizeof(pte));
    return frame;
}

void mmu_unmap_page(zen_paddr_t pt_base, uint32_t vpage)
{
    if (vpage >= ZEN_PT_ENTRIES || pt_base == 0) {
        return;
    }

    zen_pte_t pte = 0;
    zen_paddr_t pte_addr = pt_base + vpage * sizeof(zen_pte_t);
    hal_ram_read(&pte, pte_addr, sizeof(pte));

    if (pte & ZEN_PTE_PRESENT) {
        uint32_t frame = pte_get_frame(pte);
        mmu_frame_free(frame);
        pte = 0;
        hal_ram_write(pte_addr, &pte, sizeof(pte));
    }
}

zen_paddr_t mmu_translate(zen_paddr_t pt_base, zen_addr_t vaddr)
{
    uint32_t vpage  = vaddr >> ZEN_PAGE_SHIFT;
    uint32_t offset = vaddr & (ZEN_PAGE_SIZE - 1);

    if (vpage >= ZEN_PT_ENTRIES || pt_base == 0) {
        hal_irq_raise(ZEN_IRQ_FAULT, NULL);
        return 0;
    }

    zen_pte_t pte = 0;
    hal_ram_read(&pte, pt_base + vpage * sizeof(zen_pte_t), sizeof(pte));

    if (!(pte & ZEN_PTE_PRESENT)) {
        hal_irq_raise(ZEN_IRQ_FAULT, NULL);
        return 0;
    }

    /* Set accessed bit */
    pte |= ZEN_PTE_ACCESSED;
    hal_ram_write(pt_base + vpage * sizeof(zen_pte_t), &pte, sizeof(pte));

    uint32_t frame = pte_get_frame(pte);
    return (frame << ZEN_PAGE_SHIFT) | offset;
}

zen_addr_t mmu_sbrk(zen_paddr_t pt_base, zen_addr_t *brk, int32_t increment)
{
    if (!brk || pt_base == 0) {
        return (zen_addr_t)ZEN_EINVAL;
    }

    zen_addr_t old_brk = *brk;

    if (increment == 0) {
        return old_brk;
    }

    zen_addr_t new_brk = old_brk + (zen_addr_t)increment;

    if (increment > 0) {
        /* Map new pages */
        uint32_t old_page = old_brk >> ZEN_PAGE_SHIFT;
        uint32_t new_page = (new_brk - 1) >> ZEN_PAGE_SHIFT;

        for (uint32_t p = old_page; p <= new_page; p++) {
            /* Check if already mapped */
            zen_pte_t pte = 0;
            hal_ram_read(&pte, pt_base + p * sizeof(zen_pte_t), sizeof(pte));
            if (!(pte & ZEN_PTE_PRESENT)) {
                if (mmu_map_page(pt_base, p) == 0) {
                    return (zen_addr_t)ZEN_ENOMEM;
                }
            }
        }
    }

    *brk = new_brk;
    return old_brk;
}
