#include <stdio.h>
#include <string.h>
#include <ulib.h>

#define PAGE_SIZE 4096
#define NPAGES 4

static volatile int shared_int = 0x1234;
static volatile char shared_buf[NPAGES * PAGE_SIZE];

int main(void)
{
    int pid, code;

    memset((void *)shared_buf, 0x11, sizeof(shared_buf));

    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        assert(shared_int == 0x1234);
        assert(shared_buf[0] == 0x11);
        assert(shared_buf[PAGE_SIZE] == 0x11);

        shared_int = 0x5678;
        shared_buf[0] = 0x22;
        shared_buf[PAGE_SIZE] = 0x33;

        assert(shared_int == 0x5678);
        assert(shared_buf[0] == 0x22);
        assert(shared_buf[PAGE_SIZE] == 0x33);

        volatile int stack_var = 0x1111;
        stack_var = 0x2222;
        assert(stack_var == 0x2222);

        exit(0);
    }

    assert(waitpid(pid, &code) == 0);
    assert(code == 0);

    assert(shared_int == 0x1234);
    assert(shared_buf[0] == 0x11);
    assert(shared_buf[PAGE_SIZE] == 0x11);

    /*
     * Nested fork: the child and grandchild share the same COW page until
     * one of them writes it.
     */
    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        int child_pid = fork();
        assert(child_pid >= 0);

        if (child_pid == 0)
        {
            shared_int = 0x9999;
            assert(shared_int == 0x9999);
            exit(0);
        }

        assert(waitpid(child_pid, &code) == 0);
        assert(code == 0);
        assert(shared_int == 0x1234);
        exit(0);
    }

    assert(waitpid(pid, &code) == 0);
    assert(code == 0);
    assert(shared_int == 0x1234);

    /*
     * After the child exits, the parent has the last mapping.  Writing the
     * COW page must upgrade it in place, without allocating another page.
     */
    shared_int = 0x4321;
    assert(shared_int == 0x4321);

    /*
     * Exercise repeated fork/wait to check reference-count and cleanup paths.
     */
    for (int i = 0; i < 8; i++)
    {
        pid = fork();
        assert(pid >= 0);

        if (pid == 0)
        {
            shared_int = 0x2000 + i;
            assert(shared_int == 0x2000 + i);
            exit(0);
        }

        assert(waitpid(pid, &code) == 0);
        assert(code == 0);
        assert(shared_int == 0x4321);
    }

    cprintf("cowtest pass.\n");
    return 0;
}
