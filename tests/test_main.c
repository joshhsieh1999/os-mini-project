#include "test/test.h"

int g_tests_run    = 0;
int g_tests_passed = 0;

extern void test_hal(void);
extern void test_syscall(void);
extern void test_process(void);
extern void test_mmu(void);
extern void test_vfs(void);
extern void test_preemption(void);
extern void test_net(void);

int main(void)
{
    test_hal();
    test_syscall();
    test_process();
    test_mmu();
    test_vfs();
    test_preemption();
    test_net();
    TEST_SUMMARY();
    return 0;
}
