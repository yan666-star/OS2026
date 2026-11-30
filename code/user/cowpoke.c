#include <stdio.h>
#include <ulib.h>
#include <syscall.h>

static volatile unsigned char shared_byte = 0x11;

int main(void)
{
    int pid, code;

    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        /*
         * This writes through the kernel path.  The fixed kernel breaks COW
         * first; the vulnerable kernel writes the shared physical page.
         */
        assert(sys_cow_poke((uintptr_t)&shared_byte, 0x22) == 0);
        assert(shared_byte == 0x22);
        exit(0);
    }

    assert(waitpid(pid, &code) == 0);
    assert(code == 0);

#ifdef COW_DEMO_VULN
    assert(shared_byte == 0x22);
    cprintf("dirty cow reproduced: parent sees 0x%x.\n", shared_byte);
#else
    assert(shared_byte == 0x11);
    cprintf("dirty cow prevented: parent sees 0x%x.\n", shared_byte);
#endif

    return 0;
}
