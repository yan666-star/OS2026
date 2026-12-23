#include <proc.h>
#include <kmalloc.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);
void switch_to(struct context *from, struct context *to);

// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, PROC_NAME_LEN);
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}


// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}


// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}


// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}

// lab5 function4: process exit, deferred reclamation and orphan adoption.
// do_exit - called by sys_exit
//   1. call exit_mmap & put_pgdir & mm_destroy to free the almost all memory space of process
//   2. set process' state as PROC_ZOMBIE, then call wakeup_proc(parent) to ask parent reclaim itself.
//   3. call scheduler to switch to other process
int do_exit(int error_code)
{
    if (current == idleproc || current == initproc)
    {
        panic("idleproc/initproc cannot exit.\n");
    }

    struct mm_struct *mm = current->mm;
    if (mm != NULL)
    {
        // Never free a page table while the CPU is still using it.
        lsatp(boot_pgdir_pa);
        flush_tlb();
        current->pgdir = boot_pgdir_pa;
        current->mm = NULL;
        if (mm_count_dec(mm) == 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    {
        current->exit_code = error_code;
        current->wait_state = 0;
        current->state = PROC_ZOMBIE;
        struct proc_struct *parent = current->parent;
        if (parent->wait_state == WT_CHILD)
        {
            wakeup_proc(parent);
        }

        // init becomes the parent of both living and zombie children.
        while (current->cptr != NULL)
        {
            struct proc_struct *child = current->cptr;
            current->cptr = child->optr;
            if (current->cptr != NULL)
            {
                current->cptr->yptr = NULL;
            }
            child->parent = initproc;
            child->yptr = NULL;
            child->optr = initproc->cptr;
            if (initproc->cptr != NULL)
            {
                initproc->cptr->yptr = child;
            }
            initproc->cptr = child;
            if (child->state == PROC_ZOMBIE && initproc->wait_state == WT_CHILD)
            {
                wakeup_proc(initproc);
            }
        }
        // Keep the PCB, kernel stack and PID links until do_wait reaps us.
        schedule();
    }
    local_intr_restore(intr_flag);
    panic("do_exit returned after scheduling a zombie.\n");
}

int do_yield(void)
{
    current->need_resched = 1;
    return 0;
}

int do_kill(int pid)
{
    int ret = -E_INVAL;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        struct proc_struct *proc = find_proc(pid);
        if (proc != NULL && proc != idleproc && proc != initproc)
        {
            ret = -E_KILLED;
            if (!(proc->flags & PF_EXITING) && proc->state != PROC_ZOMBIE)
            {
                proc->flags |= PF_EXITING;
                if (proc->state == PROC_SLEEPING && (proc->wait_state & WT_INTERRUPTED))
                {
                    wakeup_proc(proc);
                }
                ret = 0;
            }
        }
    }
    local_intr_restore(intr_flag);
    return ret;
}

#define __KERNEL_EXECVE(name, binary, size) ({           \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, binary, (size_t)(size));         \
})

#define KERNEL_EXECVE(x) ({                                    \
    extern unsigned char _binary_obj___user_##x##_out_start[], \
        _binary_obj___user_##x##_out_size[];                   \
    __KERNEL_EXECVE(#x, _binary_obj___user_##x##_out_start,    \
                    _binary_obj___user_##x##_out_size);        \
})

#define __KERNEL_EXECVE2(x, xstart, xsize) ({   \
    extern unsigned char xstart[], xsize[];     \
    __KERNEL_EXECVE(#x, xstart, (size_t)xsize); \
})

#define KERNEL_EXECVE2(x, xstart, xsize) __KERNEL_EXECVE2(x, xstart, xsize)


//lab5 function2 2413777
static int
load_icode(unsigned char *binary, size_t size)
{
    enum { ELF_CLASS_64 = 2, ELF_LITTLE_ENDIAN = 1, ELF_EXEC = 2, ELF_RISCV = 243 };
    struct elfhdr elf;
    if (size < sizeof(elf))
    {
        return -E_INVAL_ELF;
    }
    memcpy(&elf, binary, sizeof(elf));
    if (elf.e_magic != ELF_MAGIC || elf.e_elf[0] != ELF_CLASS_64 ||
        elf.e_elf[1] != ELF_LITTLE_ENDIAN || elf.e_type != ELF_EXEC ||
        elf.e_machine != ELF_RISCV || elf.e_phentsize != sizeof(struct proghdr) ||
        elf.e_phoff > size || elf.e_phnum > (size - elf.e_phoff) / sizeof(struct proghdr) ||
        (elf.e_entry & 1) != 0)
    {
        return -E_INVAL_ELF;
    }

    struct mm_struct *mm = mm_create();
    if (mm == NULL)
    {
        return -E_NO_MEM;
    }
    int ret = setup_pgdir(mm);
    if (ret != 0)
    {
        mm_destroy(mm);
        return ret;
    }

    const uintptr_t stack_bottom = USTACKTOP - USTACKSIZE;
    bool executable_entry = 0;
    for (unsigned int i = 0; i < elf.e_phnum; i++)
    {
        struct proghdr ph;
        memcpy(&ph, binary + elf.e_phoff + i * sizeof(ph), sizeof(ph));
        if (ph.p_type != ELF_PT_LOAD)
        {
            continue;
        }
        if (ph.p_filesz > ph.p_memsz || ph.p_offset > size ||
            ph.p_filesz > size - ph.p_offset)
        {
            ret = -E_INVAL_ELF;
            goto failed;
        }
        if (ph.p_memsz == 0)
        {
            continue;
        }
        if (ph.p_va < USERBASE || ph.p_va >= stack_bottom ||
            ph.p_memsz > stack_bottom - ph.p_va)
        {
            ret = -E_INVAL_ELF;
            goto failed;
        }

        uint32_t vm_flags = 0, perm = PTE_U;
        if (ph.p_flags & (ELF_PF_R | ELF_PF_W))
        {
            vm_flags |= VM_READ;
            perm |= PTE_R;
        }
        if (ph.p_flags & ELF_PF_W)
        {
            vm_flags |= VM_WRITE;
            perm |= PTE_W;
        }
        if (ph.p_flags & ELF_PF_X)
        {
            vm_flags |= VM_EXEC;
            perm |= PTE_X;
        }
        if (vm_flags == 0)
        {
            ret = -E_INVAL_ELF;
            goto failed;
        }

        ret = mm_map(mm, ph.p_va, ph.p_memsz, vm_flags, NULL);
        if (ret != 0)
        {
            if (ret == -E_INVAL)
            {
                ret = -E_INVAL_ELF;
            }
            goto failed;
        }
        uintptr_t start = ph.p_va, file_end = start + ph.p_filesz;
        uintptr_t mem_end = start + ph.p_memsz;
        for (uintptr_t va = ROUNDDOWN(start, PGSIZE); va < mem_end; va += PGSIZE)
        {
            struct Page *page = pgdir_alloc_page(mm->pgdir, va, perm);
            if (page == NULL)
            {
                ret = -E_NO_MEM;
                goto failed;
            }
            unsigned char *dst = page2kva(page);
            memset(dst, 0, PGSIZE);
            uintptr_t copy_start = va < start ? start : va;
            uintptr_t copy_end = file_end < va + PGSIZE ? file_end : va + PGSIZE;
            if (copy_start < copy_end)
            {
                memcpy(dst + (copy_start - va), binary + ph.p_offset + (copy_start - start),
                       copy_end - copy_start);
            }
        }
        if ((vm_flags & VM_EXEC) && start <= elf.e_entry && elf.e_entry < mem_end)
        {
            executable_entry = 1;
        }
    }
    if (!executable_entry)
    {
        ret = -E_INVAL_ELF;
        goto failed;
    }

    ret = mm_map(mm, stack_bottom, USTACKSIZE, VM_READ | VM_WRITE | VM_STACK, NULL);
    if (ret != 0)
    {
        goto failed;
    }
    // Keep the lowest page unmapped as a guard page.
    for (uintptr_t va = stack_bottom + PGSIZE; va < USTACKTOP; va += PGSIZE)
    {
        struct Page *page = pgdir_alloc_page(mm->pgdir, va, PTE_U | PTE_R | PTE_W);
        if (page == NULL)
        {
            ret = -E_NO_MEM;
            goto failed;
        }
        memset(page2kva(page), 0, PGSIZE);
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    {
        struct trapframe *tf = current->tf;
        uintptr_t status = tf->status;
        memset(tf, 0, sizeof(*tf));
        tf->epc = elf.e_entry;
        tf->gpr.sp = USTACKTOP;
        tf->status = (status & ~(SSTATUS_SPP | SSTATUS_SIE)) | SSTATUS_SPIE;

        mm_count_inc(mm);
        current->mm = mm;
        current->pgdir = PADDR(mm->pgdir);
        lsatp(current->pgdir);
        flush_tlb();
        asm volatile("fence.i" ::: "memory");
    }
    local_intr_restore(intr_flag);
    return 0;

failed:
    exit_mmap(mm);
    put_pgdir(mm);
    mm_destroy(mm);
    return ret;
}

//lab5 function2 2413777
int
do_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    struct mm_struct *old_mm = current->mm;
    char local_name[PROC_NAME_LEN + 1] = {0};
    size_t name_len = len < PROC_NAME_LEN ? len : PROC_NAME_LEN;
    if ((name_len != 0 && !copy_from_user(old_mm, local_name, name, name_len, 0)) ||
        !user_mem_check(old_mm, (uintptr_t)binary, size, 0))
    {
        return -E_INVAL;
    }

    // The ELF can be in old_mm. Keep it mapped until all bytes have been loaded.
    int ret = load_icode(binary, size);
    if (ret != 0)
    {
        return ret;
    }
    if (old_mm != NULL && mm_count_dec(old_mm) == 0)
    {
        exit_mmap(old_mm);
        put_pgdir(old_mm);
        mm_destroy(old_mm);
    }
    set_proc_name(current, local_name);
    return 0;
}

//lab5 function2 2413777
static int
kernel_execve(const char *name, unsigned char *binary, size_t size)
{
    struct trapframe *old_tf = current->tf;
    struct trapframe *tf = (struct trapframe *)(current->kstack + KSTACKSIZE) - 1;
    uintptr_t old_status = tf->status;
    tf->status = read_csr(sstatus);
    current->tf = tf;
    int ret = do_execve(name, strlen(name), binary, size);
    if (ret != 0)
    {
        tf->status = old_status;
        current->tf = old_tf;
        return ret;
    }

    // The first user program enters through the existing trap-return path.
    intr_disable();
    forkrets(tf);
    panic("kernel_execve returned from forkrets.\n");
}

//lab5 function2 2413777
static int
user_main(void *arg)
{
#ifdef TEST
    return KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    return KERNEL_EXECVE(hello);
#endif
}

//lab5 function2 2413777
int
do_wait(int pid, int *code_store)
{
    if (pid < 0 || pid >= MAX_PID)
    {
        return -E_BAD_PROC;
    }
    if (code_store != NULL &&
        !user_mem_check(current->mm, (uintptr_t)code_store, sizeof(*code_store), 1))
    {
        return -E_INVAL;
    }

    for (;;)
    {
        bool intr_flag;
        local_intr_save(intr_flag);
        if (current->flags & PF_EXITING)
        {
            local_intr_restore(intr_flag);
            return do_exit(-E_KILLED);
        }

        struct proc_struct *child = pid == 0 ? current->cptr : find_proc(pid);
        if (child == NULL || child->parent != current)
        {
            local_intr_restore(intr_flag);
            return -E_BAD_PROC;
        }
        if (pid == 0)
        {
            while (child != NULL && child->state != PROC_ZOMBIE)
            {
                child = child->optr;
            }
        }
        if (child != NULL && child->state == PROC_ZOMBIE)
        {
            if (code_store != NULL && !copy_to_user(current->mm, code_store, &child->exit_code,
                                                    sizeof(*code_store)))
            {
                local_intr_restore(intr_flag);
                return -E_INVAL;
            }
            unhash_proc(child);
            remove_links(child);
            local_intr_restore(intr_flag);
            put_kstack(child);
            kfree(child);
            // The wait/waitpid ABI uses zero for a successful reap.
            return 0;
        }

        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
        local_intr_restore(intr_flag);
    }
}

//lab5 function2 2413777
// init_main - the second kernel thread used to create user_main kernel threads
static int
init_main(void *arg)
{
    /* Preserve the Lab 4 kernel-thread startup path. */
    cprintf("this initproc, pid = %d, name = \"%s\"\n", current->pid, get_proc_name(current));
    kmalloc_trim();
    size_t free_pages_before = nr_free_pages();
    int pid = kernel_thread(user_main, NULL, 0);
    if (pid < 0)
    {
        panic("create user_main failed: %e.\n", pid);
    }

    int ret;
    while ((ret = do_wait(0, NULL)) == 0)
    {
    }
    if (ret != -E_BAD_PROC)
    {
        panic("init_main: waiting for user processes failed: %e.\n", ret);
    }
    assert(current == initproc && current->cptr == NULL && nr_process == 2);
    cprintf("all user-mode processes have quit.\n");
    kmalloc_trim();
    if (nr_free_pages() == free_pages_before)
    {
        cprintf("init check memory pass.\n");
    }

    // init must stay alive even after its last child has been reaped.
    for (;;)
    {
        bool intr_flag;
        local_intr_save(intr_flag);
        current->state = PROC_SLEEPING;
        schedule();
        local_intr_restore(intr_flag);
    }
}

//LAB4 function2 2413777
//lab5 function2 2413777 update alloc_proc
//lab6 function1-1 2413777 update alloc_proc

static struct proc_struct *
alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(struct proc_struct));
    if (proc != NULL)
    {
        memset(proc, 0, sizeof(struct proc_struct));
        proc->state = PROC_UNINIT;
        proc->pid = -1;
        proc->pgdir = boot_pgdir_pa;
        proc->parent = proc->cptr = proc->yptr = proc->optr = NULL;
        proc->wait_state = 0;
        list_init(&proc->list_link);
        list_init(&proc->hash_link);

        proc->rq = NULL;
        list_init(&proc->run_link);
        proc->time_slice = 0;
        skew_heap_init(&proc->lab6_run_pool);
        proc->lab6_stride = 0;
        proc->lab6_priority = 1;
        proc->lab6_burst = 0;
        proc->lab6_enqueue_tick = 0;
    }
    return proc;
}

// lab5 function3: share CLONE_VM or duplicate the complete user address space.
static int
copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    struct mm_struct *old_mm = current->mm;
    if (old_mm == NULL)
    {
        // alloc_proc already selected the boot page table for kernel threads.
        return 0;
    }

    struct mm_struct *mm = old_mm;
    if (!(clone_flags & CLONE_VM))
    {
        mm = mm_create();
        if (mm == NULL)
        {
            return -E_NO_MEM;
        }
        int ret = setup_pgdir(mm);
        if (ret != 0)
        {
            mm_destroy(mm);
            return ret;
        }
        lock_mm(old_mm);
        ret = dup_mmap(mm, old_mm);
        unlock_mm(old_mm);
        if (ret != 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
            return ret;
        }
    }
    mm_count_inc(mm);
    proc->mm = mm;
    proc->pgdir = PADDR(mm->pgdir);
    return 0;
}

static void
copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf)
{
    proc->tf = (struct trapframe *)(proc->kstack + KSTACKSIZE
                                   - sizeof(struct trapframe));
    memcpy(proc->tf, tf, sizeof(struct trapframe));
    proc->tf->gpr.a0 = 0;
    if (esp == 0)
    {
        esp = (uintptr_t)proc->tf;
    }
    proc->tf->gpr.sp = esp;
    proc->tf->status |= SSTATUS_SPIE;

    memset(&proc->context, 0, sizeof(struct context));
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)proc->tf;
}

// lab5 function3: prepare privately, then publish the child atomically.
// 依赖 Lab4 的 PCB/内核栈/copy_thread 创建路径，接入 Lab5 的 mm 和父子链。
int
do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    int ret = -E_NO_FREE_PROC;
    struct proc_struct *proc;
    bool intr_flag;

    if (nr_process >= MAX_PROCESS)
    {
        return ret;
    }
    ret = -E_NO_MEM;
    if ((proc = alloc_proc()) == NULL)
    {
        return ret;
    }
    proc->parent = current;
    /* Challenge 1: inherit the declared CPU burst so that SJF/SRTF/HRRN can
     * order the child at enqueue time (before the child ever runs). */
    proc->lab6_burst = current->lab6_burst;
    proc->lab6_priority = current->lab6_priority;
    if ((ret = setup_kstack(proc)) != 0)
    {
        goto bad_fork_cleanup_proc;
    }
    if ((ret = copy_mm(clone_flags, proc)) != 0)
    {
        goto bad_fork_cleanup_kstack;
    }
    copy_thread(proc, stack, tf);

    local_intr_save(intr_flag);
    proc->pid = get_pid();
    hash_proc(proc);
    set_links(proc);
    wakeup_proc(proc);
    local_intr_restore(intr_flag);
    return proc->pid;

bad_fork_cleanup_kstack:
    put_kstack(proc);
bad_fork_cleanup_proc:
    kfree(proc);
    return ret;
}

//lab5 function2 2413777 update kernel_thread
int
kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(struct trapframe));
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    /* Lab 4 kernel threads start in S mode before any exec. */
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE)
                & ~SSTATUS_SIE;
    tf.epc = (uintptr_t)kernel_thread_entry;
    return do_fork(clone_flags | CLONE_VM, 0, &tf);
}

//lab5 function2 YOUR CODE
void
proc_init(void)
{
    char idle_name[PROC_NAME_LEN + 1] = "idle";
    char init_name[PROC_NAME_LEN + 1] = "init";

    list_init(&proc_list);
    for (int i = 0; i < HASH_LIST_SIZE; i++)
    {
        list_init(&hash_list[i]);
    }

    idleproc = alloc_proc();
    if (idleproc == NULL)
    {
        panic("alloc_proc for idleproc failed.\n");
    }
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    set_proc_name(idleproc, idle_name);
    current = idleproc;
    /* idleproc is counted separately from proc_list and hash_list. */
    nr_process = 1;

    int pid = kernel_thread(init_main, "Hello world!!", 0);
    if (pid <= 0)
    {
        panic("create initproc failed: %d.\n", pid);
    }
    initproc = find_proc(pid);
    assert(initproc != NULL && initproc->pid == 1);
    set_proc_name(initproc, init_name);
}


//LAB4 function3 2414010

// cpu_idle - the body of the idle thread (idleproc, pid == 0).
// It never returns.  While some process is asking for a reschedule, hand the
// CPU over; otherwise sleep in 'wfi' so that the hart stays idle until the
// next interrupt instead of burning cycles in a busy loop.
void
cpu_idle(void)
{
    while (1)
    {
        if (current->need_resched)
        {
            schedule();
        }
        else
        {
            asm volatile("wfi");
        }
    }
}

// proc_run - switch the CPU from the current process to "proc".
// NOTE: "proc" must be runnable, and the caller must not hold any lock that
//       the target process may need after it resumes.
void
proc_run(struct proc_struct *proc)
{
    if (proc == current)
    {
        return;
    }

    bool intr_flag;
    struct proc_struct *prev = current;

    // current, the page table and the switching of the execution context must
    // be updated as one atomic step, otherwise a timer interrupt could
    // observe a half-switched state and reschedule from a corrupted context.
    local_intr_save(intr_flag);
    {
        current = proc;
        proc->runs++;

        // switch to the Sv39 page table of "proc"; pgdir is a physical
        // address, and satp holds "mode | (pgdir >> 12)".
        write_csr(satp, (uintptr_t)SATP_MODE_SV39 << 60 |
                            (proc->pgdir >> RISCV_PGSHIFT));
        // writing satp does not guarantee that stale TLB entries are gone
        flush_tlb();

        // save the context of "prev" and resume "proc"; for a brand-new
        // thread ra is forkret, see copy_thread.
        switch_to(&prev->context, &proc->context);
    }
    local_intr_restore(intr_flag);
}

// For lab6, set the process's priority (bigger value will get more CPU time)
void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    if (priority == 0)
        current->lab6_priority = 1;
    else
        current->lab6_priority = priority;
}

// Challenge 1: set the estimated CPU burst of the calling process.
void lab6_set_burst(uint32_t burst)
{
    current->lab6_burst = burst;
}
