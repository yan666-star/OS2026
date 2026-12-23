#include <unistd.h>
#include <proc.h>
#include <syscall.h>
#include <trap.h>
#include <stdio.h>
#include <pmm.h>
#include <assert.h>
#include <riscv.h>
#include <clock.h>

//lab5 function1 2413777
#include <error.h>
#include <vmm.h>
#include <default_sched.h>

static bool syscall_user_range(uintptr_t start, size_t len, bool write)
{
    struct mm_struct *mm = current->mm;
    if (mm == NULL || mm->pgdir == NULL || !user_mem_check(mm, start, len, write))
    {
        return 0;
    }

    // A VMA can cover a guard page or a page that has not been mapped yet.
    pte_t required = PTE_V | PTE_U | PTE_R | (write ? PTE_W : 0);
    uintptr_t end = start + len;
    for (uintptr_t addr = ROUNDDOWN(start, PGSIZE); addr < end; addr += PGSIZE)
    {
        pte_t *entry = get_pte(mm->pgdir, addr, 0);
        if (entry == NULL || (*entry & required) != required)
        {
            return 0;
        }
    }
    return 1;
}

static int sys_exit(uint64_t arg[])
{
    return do_exit((int)arg[0]);
}

static int sys_fork(uint64_t arg[])
{
    struct trapframe *tf = current->tf;
    return do_fork(0, tf->gpr.sp, tf);
}

static int sys_wait(uint64_t arg[])
{
    int *store = (int *)(uintptr_t)arg[1];
    if (store != NULL && ((uintptr_t)store % __alignof__(int) != 0 ||
                          !syscall_user_range((uintptr_t)store, sizeof(*store), 1)))
    {
        return -E_INVAL;
    }
    return do_wait((int)arg[0], store);
}

static int sys_exec(uint64_t arg[])
{
    const char *name = (const char *)(uintptr_t)arg[0];
    size_t len = (size_t)arg[1];
    unsigned char *binary = (unsigned char *)(uintptr_t)arg[2];
    size_t size = (size_t)arg[3];
    if ((len != 0 && !syscall_user_range((uintptr_t)name, len, 0)) ||
        !syscall_user_range((uintptr_t)binary, size, 0))
    {
        return -E_INVAL;
    }
    return do_execve(name, len, binary, size);
}

static int sys_yield(uint64_t arg[])
{
    return do_yield();
}

static int sys_kill(uint64_t arg[])
{
    return do_kill((int)arg[0]);
}

static int sys_getpid(uint64_t arg[])
{
    return current->pid;
}

static int sys_putc(uint64_t arg[])
{
    cputchar((int)arg[0]);
    return 0;
}

static void print_user_mappings(const pte_t *table, uintptr_t base, unsigned int shift)
{
    uintptr_t span = (uintptr_t)1 << shift;
    for (size_t i = 0; i < NPTEENTRY; i++)
    {
        uintptr_t va = base + i * span;
        if (va >= USERTOP)
        {
            break;
        }

        pte_t entry = table[i];
        if (!(entry & PTE_V))
        {
            continue;
        }
        if (entry & (PTE_R | PTE_W | PTE_X))
        {
            if (entry & PTE_U)
            {
                cprintf("  %016lx-%016lx %c%c%c\n", (unsigned long)va,
                        (unsigned long)(va + span),
                        (entry & PTE_R) ? 'r' : '-', (entry & PTE_W) ? 'w' : '-',
                        (entry & PTE_X) ? 'x' : '-');
            }
        }
        else if (shift > PTXSHIFT)
        {
            print_user_mappings(KADDR(PDE_ADDR(entry)), va, shift - (PDX1SHIFT - PDX0SHIFT));
        }
    }
}

void print_pgdir(void)
{
    struct mm_struct *mm = current->mm;
    if (mm != NULL && mm->pgdir != NULL)
    {
        cprintf("user page table for pid %d:\n", current->pid);
        print_user_mappings(mm->pgdir, 0, PDX1SHIFT);
    }
}

static int sys_pgdir(uint64_t arg[])
{
    print_pgdir();
    return 0;
}

/*
 * Test-only path for the Dirty COW experiment.
 *
 * The fixed version first breaks a COW mapping through do_pgfault() and then
 * writes the process's private page.  COW_DEMO_VULN deliberately writes the
 * physical page behind the PTE without breaking COW, simulating a kernel
 * write path such as /proc/self/mem that bypasses COW.
 */
static int sys_cow_poke(uint64_t arg[])
{
    struct mm_struct *mm = current->mm;
    uintptr_t addr = (uintptr_t)arg[0];
    int value = (int)arg[1];

    if (mm == NULL || mm->pgdir == NULL ||
        !user_mem_check(mm, addr, sizeof(unsigned char), 1))
    {
        return -E_INVAL;
    }

    uintptr_t la = ROUNDDOWN(addr, PGSIZE);
    pte_t *ptep = get_pte(mm->pgdir, la, 0);
    if (ptep == NULL || (*ptep & (PTE_V | PTE_U)) != (PTE_V | PTE_U))
    {
        return -E_INVAL;
    }

#ifndef COW_DEMO_VULN
    if (*ptep & PTE_COW)
    {
        int ret = do_pgfault(mm, CAUSE_STORE_PAGE_FAULT, addr);
        if (ret != 0)
        {
            return ret;
        }
        ptep = get_pte(mm->pgdir, la, 0);
        if (ptep == NULL || !(*ptep & PTE_V))
        {
            return -E_INVAL;
        }
    }
#endif

    *(volatile unsigned char *)page2kva(pte2page(*ptep)) = (unsigned char)value;
    return 0;
}

static int sys_gettime(uint64_t arg[]){
    return (int)ticks*10;
}
static int sys_lab6_set_priority(uint64_t arg[]){
    uint64_t priority = (uint64_t)arg[0];
    lab6_set_priority(priority);
    return 0;
}
static int sys_lab6_set_burst(uint64_t arg[]){
    lab6_set_burst((uint32_t)arg[0]);
    return 0;
}
static int sys_sched_select(uint64_t arg[]){
    const char *name = (const char *)(uintptr_t)arg[0];
    if (!user_mem_check(current->mm, (uintptr_t)name, PROC_NAME_LEN + 1, 0))
    {
        return -E_INVAL;
    }
    return sched_select_class(name);
}

static int (*syscalls[])(uint64_t arg[]) = {
    [SYS_exit]              sys_exit,
    [SYS_fork]              sys_fork,
    [SYS_wait]              sys_wait,
    [SYS_exec]              sys_exec,
    [SYS_yield]             sys_yield,
    [SYS_kill]              sys_kill,
    [SYS_getpid]            sys_getpid,
    [SYS_putc]              sys_putc,
    [SYS_pgdir]             sys_pgdir,
    [SYS_gettime]           sys_gettime,
    [SYS_lab6_set_priority] sys_lab6_set_priority,
    [SYS_cow_poke]          sys_cow_poke,
    [SYS_lab6_set_burst]    sys_lab6_set_burst,
    [SYS_sched_select]      sys_sched_select,
};

#define NUM_SYSCALLS        ((sizeof(syscalls)) / (sizeof(syscalls[0])))

void syscall(void)
{
    struct trapframe *tf = current->tf;
    uintptr_t number = tf->gpr.a0;
    int result;
    if (number < NUM_SYSCALLS && syscalls[number] != NULL)
    {
        uint64_t arg[5] = {tf->gpr.a1, tf->gpr.a2, tf->gpr.a3, tf->gpr.a4, tf->gpr.a5};
        result = syscalls[number](arg);
    }
    else
    {
        cprintf("invalid syscall %lu from pid %d\n", (unsigned long)number, current->pid);
        print_trapframe(tf);
        result = -E_INVAL;
    }
    tf->gpr.a0 = (uintptr_t)(intptr_t)result;
}
