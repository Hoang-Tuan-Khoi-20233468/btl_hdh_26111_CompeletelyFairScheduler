#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

#define NICE_0_LOAD    1024ULL
#define VRUNTIME_SCALE 1024ULL
// Thưởng tối đa 1 tick chuẩn (1024) cho tiến trình ngủ dậy để vẫn phản hồi nhanh nhưng không chiếm dụng CPU
#define SLEEPER_BONUS NICE_0_LOAD

struct cpu cpus[NCPU];

struct proc proc[NPROC];
struct rb_root cfs_rq; // hàng đợi CFS toàn cục

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.

// Bảng tra cứu trọng số CPU chuẩn CFS (tương ứng nice từ -20 đến +19)
const uint64 prio_to_weight[40] = {
  /* -20 */ 88761, 71755, 56483, 46273, 36291,
  /* -15 */ 29154, 23254, 18705, 14949, 11916,
  /* -10 */ 9548,  7620,  6100,  4904,  3906,
  /*  -5 */ 3121,  2501,  1991,  1586,  1277,
  /*   0 */ 1024,  820,   655,   526,   423,
  /*   5 */ 335,   272,   215,   172,   137,
  /*  10 */ 110,   87,    70,    56,    45,
  /*  15 */ 36,    29,    23,    18,    15,
};

// Hàm chuyển đổi từ nice sang trọng số weight
uint64
nice_to_weight(int nice)
{
  if (nice < -20)
    nice = -20;
  if (nice > 19)
    nice = 19;
  return prio_to_weight[nice + 20];
}

// Cập nhật min_vruntime đơn điệu tăng (gọi khi đang giữ cfs_rq.lock)
static void
update_min_vruntime(struct proc *curr)
{
  uint64 vruntime = cfs_rq.min_vruntime;

  if (curr != 0 && curr->state == RUNNING) {
    vruntime = curr->vruntime;
  }

  if (cfs_rq.leftmost != 0) {
    if (curr == 0 || curr->state != RUNNING ||
        cfs_rq.leftmost->vruntime < vruntime) {
      vruntime = cfs_rq.leftmost->vruntime;
    }
  }

  // Đảm bảo min_vruntime chỉ tăng hoặc giữ nguyên, không bao giờ giảm
  if (vruntime > cfs_rq.min_vruntime) {
    cfs_rq.min_vruntime = vruntime;
  }
}

// Cập nhật vruntime và số tick đã chạy cho tiến trình hiện tại
void
update_vruntime(struct proc *p)
{
  if (p == 0 || p->state != RUNNING)
    return;

  // Đảm bảo weight hợp lệ TRƯỚC khi thực hiện phép chia
  if (p->weight == 0)
    p->weight = NICE_0_LOAD;

  // Mỗi ngắt timer tương ứng với 1 tick thực tế
  uint64 delta_exec = 1;
  p->runtime_ticks += delta_exec;

  // Tính gia số vruntime với hệ số phóng đại (1024 * 1024)
  uint64 delta_vruntime =
    (delta_exec * NICE_0_LOAD * VRUNTIME_SCALE) / p->weight;
  if (delta_vruntime == 0)
    delta_vruntime = 1;

  p->vruntime += delta_vruntime;

  // Đồng bộ lại min_vruntime của hàng đợi CFS
  acquire(&cfs_rq.lock);
  update_min_vruntime(p);
  release(&cfs_rq.lock);
}
// Cần giữ cfs_rq.lock. p đã được gỡ khỏi cây (đang chuẩn bị chạy).
static uint64
cfs_calc_slice(struct proc *p)
{
  uint64 nr = cfs_rq.nr_running + 1;
  uint64 period = SCHED_LATENCY;

  if (nr * SCHED_MIN_GRAN > period)
    period = nr * SCHED_MIN_GRAN;

  uint64 total_weight = cfs_rq.load_weight + p->weight;
  if (total_weight == 0)
    return SCHED_MIN_GRAN;

  uint64 slice = period * p->weight / total_weight;
  if (slice < SCHED_MIN_GRAN)
    slice = SCHED_MIN_GRAN;

  return slice;
}

// Gọi mỗi tick sau update_vruntime(). 1 = p nên nhường CPU.
int
cfs_should_resched(struct proc *p)
{
  uint64 nr;

  if (p == 0 || p->state != RUNNING)
    return 0;

  acquire(&cfs_rq.lock);
  nr = cfs_rq.nr_running;
  release(&cfs_rq.lock);

  if (nr == 0)
    return 0;

  // Có tiến trình vừa thức dậy với vruntime thấp hơn hẳn: nhường ngay.
  if (p->need_resched)
    return 1;

  return (p->runtime_ticks - p->start_tick) >= p->time_slice;
}
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if (pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int)(p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;

  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
  rb_init(&cfs_rq);
  for (p = proc; p < &proc[NPROC]; p++) {
    initlock(&p->lock, "proc");
    p->state = UNUSED;
    p->kstack = KSTACK((int)(p - proc));
    rb_node_init(&p->cfs_node, p);
  }
}

// Đưa p vào cây CFS. Gọi khi đang giữ p->lock và p->state == RUNNABLE.
// Thứ tự khoá: p->lock rồi cfs_rq.lock.
static void
cfs_enqueue(struct proc *p)
{
  if (!holding(&p->lock))
    panic("cfs_enqueue: p->lock");
  if (p->cfs_node.on_rq) // đã ở trong cây: không đổi khoá của nút
    return;
  p->cfs_node.pid = p->pid;
  p->cfs_node.vruntime = p->vruntime;
  acquire(&cfs_rq.lock);
  rb_insert(&cfs_rq, &p->cfs_node);
  cfs_rq.load_weight += p->weight;
  release(&cfs_rq.lock);
}

// Gỡ p khỏi cây CFS (nếu đang ở trong). Gọi khi đang giữ p->lock.
// Gỡ p khỏi cây CFS (nếu đang ở trong). Gọi khi đang giữ p->lock.
static void __attribute__((unused))
cfs_dequeue(struct proc *p)
{
  acquire(&cfs_rq.lock);
  if (p->cfs_node.on_rq) {
    rb_delete(&cfs_rq, &p->cfs_node);
    cfs_rq.load_weight -= p->weight;
  }
  release(&cfs_rq.lock);
}
// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu *
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc *
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
allocpid()
{
  int pid;

  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc *
allocproc(void)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;

  // Allocate a trapframe page.
  if ((p->trapframe = (struct trapframe *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if (p->pagetable == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  // Khởi tạo các trường CFS cho tiến trình mới
  uint64 base_vruntime = 0;
  acquire(&cfs_rq.lock);
  base_vruntime = cfs_rq.min_vruntime;
  release(&cfs_rq.lock);
  if (myproc() != 0 && myproc()->vruntime > base_vruntime) {
    base_vruntime = myproc()->vruntime;
  }

  p->vruntime = base_vruntime;
  p->nice = 0;
  p->weight = NICE_0_LOAD;
  p->start_tick = 0;
  p->runtime_ticks = 0;
  p->time_slice = 0;
  p->need_resched = 0;
  rb_node_init(&p->cfs_node, p);
  p->cfs_node.pid = p->pid;
  p->cfs_node.vruntime = p->vruntime;
  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if (p->trapframe)
    kfree((void *)p->trapframe);
  p->trapframe = 0;
  if (p->pagetable)
    proc_freepagetable(p->pagetable, p->sz);
  p->pagetable = 0;
  p->sz = 0;
  p->pid = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->state = UNUSED;

  p->vruntime = 0;
  p->nice = 0;
  p->weight = 0;
  p->start_tick = 0;
  p->runtime_ticks = 0;
  p->time_slice = 0;
  p->need_resched = 0;
  if (p->cfs_node.on_rq)
    panic("freeproc: con trong cay");
  rb_node_init(&p->cfs_node, 0);
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if (pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if (mappages(pagetable, TRAMPOLINE, PGSIZE, (uint64)trampoline,
               PTE_R | PTE_X) < 0) {
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if (mappages(pagetable, TRAPFRAME, PGSIZE, (uint64)(p->trapframe),
               PTE_R | PTE_W) < 0) {
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;

  p->cwd = namei("/");

  p->state = RUNNABLE;
  cfs_enqueue(p);

  release(&p->lock);
}

// Grow or shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  sz = p->sz;
  if (n > 0) {
    if (sz + n > TRAPFRAME) {
      return -1;
    }
    if ((sz = uvmalloc(p->pagetable, sz, sz + n, PTE_W)) == 0) {
      return -1;
    }
  } else if (n < 0) {
    sz = uvmdealloc(p->pagetable, sz, sz + n);
  }
  p->sz = sz;
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kfork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if ((np = allocproc()) == 0) {
    return -1;
  }

  // Copy user memory from parent to child.
  if (uvmcopy(p->pagetable, np->pagetable, p->sz) < 0) {
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // increment reference counts on open file descriptors.
  for (i = 0; i < NOFILE; i++)
    if (p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = idup(p->cwd);

  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  acquire(&np->lock);
  np->state = RUNNABLE;
  cfs_enqueue(np);
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for (pp = proc; pp < &proc[NPROC]; pp++) {
    if (pp->parent == p) {
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
kexit(int status)
{
  struct proc *p = myproc();

  if (p == initproc)
    panic("init exiting");

  // Close all open files.
  for (int fd = 0; fd < NOFILE; fd++) {
    if (p->ofile[fd]) {
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(p->cwd);
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);

  acquire(&p->lock);

  //if (p->nice != 0) {
  //  printk(
  //    "[CFS VERIFY] PID %d | nice: %d | weight: %d | ticks: %d | vruntime: %d\n",
  //    p->pid, p->nice, (int)p->weight, (int)p->runtime_ticks, (int)p->vruntime);
  //}

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
kwait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for (;;) {
    // Scan through table looking for exited children.
    havekids = 0;
    for (pp = proc; pp < &proc[NPROC]; pp++) {
      if (pp->parent == p) {
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if (pp->state == ZOMBIE) {
          // Found one.
          pid = pp->pid;
          if (addr != 0 &&
              copyout(p->pagetable, p->sz, addr, (char *)&pp->xstate,
                      sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          pp->parent = 0;
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if (!havekids || killed(p)) {
      release(&wait_lock);
      return -1;
    }

    // Wait for a child to exit.
    sleep_prepare(p); //DOC: wait-sleep
    release(&wait_lock);
    sleep();
    acquire(&wait_lock);
  }
}

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - eventually that process transfers control
//    via swtch back to the scheduler.
void
scheduler(void)
{
  struct proc *p;
  struct rb_node *n;
  struct cpu *c = mycpu();

  c->proc = 0;
  for (;;) {
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting. Then turn them back off
    // to avoid a possible race between an interrupt
    // and wfi.
    intr_on();
    intr_off();

    // Pha 1: Xem ứng viên có vruntime nhỏ nhất trên cây (O(1))
    acquire(&cfs_rq.lock);
    n = rb_min(&cfs_rq);
    p = (n != 0) ? n->proc : 0;
    release(&cfs_rq.lock);

    if (p == 0) {
      // nothing to run; stop running on this core until an interrupt.
      asm volatile("wfi");
      continue;
    }

    // Pha 2: Khóa đúng thứ tự p->lock trước, cfs_rq.lock sau
    acquire(&p->lock);
    acquire(&cfs_rq.lock);

    // Kiểm tra lại vì giữa Pha 1 và Pha 2 một CPU khác có thể đã lấy mất p
    if (p->state == RUNNABLE && p->cfs_node.on_rq) {
      rb_delete(&cfs_rq, &p->cfs_node);
      cfs_rq.load_weight -= p->weight;
      p->time_slice = cfs_calc_slice(p);
      p->start_tick = p->runtime_ticks;
      p->need_resched = 0;

      p->state = RUNNING;
      update_min_vruntime(p);
      release(&cfs_rq.lock);

      // Switch to chosen process.  It is the process's job
      // to release its lock and then reacquire it
      // before jumping back to us.
      c->proc = p;
      swtch(&c->context, &p->context);

      // Don't re-enable interrupts on release.
      mycpu()->intena = 0;

      // Process is done running for now.
      // It should have changed its p->state before coming back.
      c->proc = 0;
    } else {
      release(&cfs_rq.lock);
    }
    release(&p->lock);
  }
}
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if (!holding(&p->lock))
    panic("sched p->lock");
  if (mycpu()->noff != 1)
    panic("sched locks");
  if (p->state == RUNNING)
    panic("sched RUNNING");
  if (intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  cfs_enqueue(p);
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    first = 0;

    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){"/init", 0});
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Register current process as waiting for wakeups on chan.
void
sleep_prepare(void *chan)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (chan == 0)
    panic("sleep_prepare: zero chan");
  p->chan = chan;
  release(&p->lock);
}

// Put the thread to sleep.  Assumes sleep_prepare() was called before.
// If the channel registered by sleep_prepare() has been woken up in
// the meantime, do not go to sleep, and instead return immediately.
void
sleep(void)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (p->chan != 0) {
    p->state = SLEEPING;
    sched();
  }
  release(&p->lock);
}

// Wake up all processes sleeping on channel chan.
// Gọi khi đang giữ p->lock, sau khi p vừa được đưa vào cây do thức dậy.
// Nếu có tiến trình đang chạy mà vruntime lớn hơn p quá WAKEUP_GRAN thì đặt cờ
// need_resched cho tiến trình lớn nhất đó; nó nhường CPU ở ngắt đồng hồ kế tiếp.
// Chỉ ghi cờ, không lấy thêm khoá. Đọc state và vruntime của tiến trình khác
// không có khoá: sai lệch tối đa chỉ gây một lần nhường thừa.
static void
cfs_check_wakeup_preempt(struct proc *p)
{
  struct proc *victim = 0;
  uint64 worst = p->vruntime + WAKEUP_GRAN;

  for (int i = 0; i < NCPU; i++) {
    struct proc *r = cpus[i].proc;
    if (r == 0 || r == p || r->state != RUNNING)
      continue;
    if (r->vruntime > worst) {
      worst = r->vruntime;
      victim = r;
    }
  }
  if (victim)
    victim->need_resched = 1;
}

void
wakeup(void *chan)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->chan == chan) {
      // If the process is waiting for wakeups on this channel,
      // signal that the wakeup happened by clearing p->chan.
      p->chan = 0;

      // If this waiting process has gotten so far as to actually
      // go to sleep, also set it back to RUNNING.
      if (p->state == SLEEPING) {
        acquire(&cfs_rq.lock);
        uint64 min_vr = cfs_rq.min_vruntime;
        release(&cfs_rq.lock);

        uint64 thresh = (min_vr > SLEEPER_BONUS) ? (min_vr - SLEEPER_BONUS) : 0;
        if (p->vruntime < thresh) {
          p->vruntime = thresh;
        }

        p->state = RUNNABLE;
        cfs_enqueue(p);
        cfs_check_wakeup_preempt(p);
      }
    }
    release(&p->lock);
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;

  if (pid == 0)
    return -1;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->pid == pid) {
      p->killed = 1;
      if (p->state == SLEEPING) {
        acquire(&cfs_rq.lock);
        uint64 min_vr = cfs_rq.min_vruntime;
        release(&cfs_rq.lock);

        uint64 thresh = (min_vr > SLEEPER_BONUS) ? (min_vr - SLEEPER_BONUS) : 0;
        if (p->vruntime < thresh) {
          p->vruntime = thresh;
        }

        // Wake process from sleep().
        p->state = RUNNABLE;
        cfs_enqueue(p);
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;

  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if (user_dst) {
    return copyout(p->pagetable, p->sz, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if (user_src) {
    return copyin(p->pagetable, p->sz, dst, src, len);
  } else {
    memmove(dst, (char *)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
    // clang-format off
    [UNUSED]    = "unused",
    [USED]      = "used",
    [SLEEPING]  = "sleep ",
    [RUNNABLE]  = "runble",
    [RUNNING]   = "run   ",
    [ZOMBIE]    = "zombie"
    // clang-format on
  };
  struct proc *p;
  char *state;

  printk("\n");
  for (p = proc; p < &proc[NPROC]; p++) {
    if (p->state == UNUSED)
      continue;
    if (p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printk("%d %s %s", p->pid, state, p->name);
    printk("\n");
  }
}

// In trạng thái hàng đợi CFS và các tiến trình ra console (gỡ lỗi và demo).
// Không giữ khoá để không làm treo kernel khi đang gỡ lỗi (giống procdump),
// nên số liệu có thể lệch nhẹ nếu bộ lập lịch đang chạy.
// Trả về số tiến trình đang nằm trên cây (nr_running).
int
cfsdump(void)
{
  static char *states[] = {
    // clang-format off
    [UNUSED]    = "unused",
    [USED]      = "used",
    [SLEEPING]  = "sleep ",
    [RUNNABLE]  = "runble",
    [RUNNING]   = "run   ",
    [ZOMBIE]    = "zombie"
    // clang-format on
  };
  struct proc *p;
  char *state;

  printk("\ncfs_rq: nr_running=%d load_weight=%d min_vruntime=%d\n",
         (int)cfs_rq.nr_running, (int)cfs_rq.load_weight,
         (int)cfs_rq.min_vruntime);
  printk("pid state  nice weight vruntime slice name\n");
  for (p = proc; p < &proc[NPROC]; p++) {
    if (p->state == UNUSED)
      continue;
    if (p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printk("%d %s %d %d %d %d %s\n", p->pid, state, p->nice, (int)p->weight,
           (int)p->vruntime, (int)p->time_slice, p->name);
  }
  return (int)cfs_rq.nr_running;
}
