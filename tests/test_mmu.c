#include "test/test.h"
#include "zen/mmu.h"
#include "zen/hal.h"
#include "zen/errno.h"

/* Track fault occurrence */
static int g_fault_count = 0;
static void fault_handler(zen_irq_t irq, void *ctx)
{
    (void)irq;
    (void)ctx;
    g_fault_count++;
}

void test_mmu(void)
{
    TEST_SUITE("MMU / Paging");

    hal_init();
    mmu_init();

    uint32_t initial_free = mmu_free_frame_count();
    TEST_ASSERT(initial_free > 0, "free frames > 0 after init");
    TEST_ASSERT_EQ(initial_free, ZEN_TOTAL_FRAMES - 4,
                   "4 reserved frames");

    /* Frame alloc */
    uint32_t f1 = mmu_frame_alloc();
    TEST_ASSERT_NE(f1, 0u, "frame alloc returns nonzero");
    uint32_t f2 = mmu_frame_alloc();
    TEST_ASSERT_NE(f2, 0u, "second alloc returns nonzero");
    TEST_ASSERT_NE(f1, f2, "different frames");
    TEST_ASSERT_EQ(mmu_free_frame_count(), initial_free - 2,
                   "free count decremented by 2");

    /* Frame free */
    mmu_frame_free(f1);
    TEST_ASSERT_EQ(mmu_free_frame_count(), initial_free - 1,
                   "free count after freeing one");

    mmu_frame_free(f2);
    TEST_ASSERT_EQ(mmu_free_frame_count(), initial_free,
                   "free count restored");

    /* Page table create/destroy */
    zen_paddr_t pt = mmu_create_page_table();
    TEST_ASSERT_NE(pt, 0u, "page table created");

    /* Map a virtual page */
    uint32_t frame = mmu_map_page(pt, 0);
    TEST_ASSERT_NE(frame, 0u, "mapped vpage 0");

    /* Translate */
    zen_paddr_t pa = mmu_translate(pt, 0x00000042);
    TEST_ASSERT_NE(pa, 0u, "translate succeeds");
    TEST_ASSERT_EQ(pa & 0xFFF, 0x42u, "offset preserved");

    /* Write/read through translated address */
    uint32_t val = 0xCAFEBABE;
    hal_ram_write(pa, &val, sizeof(val));
    uint32_t readback = 0;
    hal_ram_read(&readback, pa, sizeof(readback));
    TEST_ASSERT_EQ(readback, 0xCAFEBABEU, "data through translation");

    /* Unmapped page fault */
    g_fault_count = 0;
    hal_irq_register(ZEN_IRQ_FAULT, fault_handler);
    mmu_translate(pt, 5 * ZEN_PAGE_SIZE); /* vpage 5 not mapped */
    TEST_ASSERT_EQ(g_fault_count, 1, "fault on unmapped page");
    hal_irq_register(ZEN_IRQ_FAULT, NULL);

    /* Unmap */
    uint32_t free_before = mmu_free_frame_count();
    mmu_unmap_page(pt, 0);
    TEST_ASSERT_EQ(mmu_free_frame_count(), free_before + 1,
                   "unmap frees frame");

    /* Destroy page table */
    free_before = mmu_free_frame_count();
    mmu_destroy_page_table(pt);
    TEST_ASSERT_EQ(mmu_free_frame_count(), free_before + 1,
                   "destroy frees PT frame");

    /* sbrk */
    pt = mmu_create_page_table();
    zen_addr_t brk = 0;
    zen_addr_t old = mmu_sbrk(pt, &brk, 100);
    TEST_ASSERT_EQ(old, 0u, "sbrk returns old brk = 0");
    TEST_ASSERT_EQ(brk, 100u, "brk advanced to 100");

    /* sbrk with 0 returns current brk */
    old = mmu_sbrk(pt, &brk, 0);
    TEST_ASSERT_EQ(old, 100u, "sbrk(0) returns current brk");

    mmu_destroy_page_table(pt);

    mmu_shutdown();
    hal_shutdown();
}
