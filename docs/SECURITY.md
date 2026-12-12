# Security model

VADOS is a hobby/teaching operating system. It enforces a real boundary between
user programs and the kernel, but it has **no user accounts, no permissions and
no cryptography**, and it has not been audited. Do not use it to protect
anything.

## What is enforced

| Mechanism | Effect | Verified by |
|---|---|---|
| Ring 3 for programs | `/bin` programs run with CPL 3 in their own address space | self-test `USER`, integration `hello` |
| Separate address spaces | each process has its own lower-half page tables; the same virtual address in two processes maps to different frames | `isolate` (two concurrent instances) |
| Supervisor-only kernel mappings | kernel half has `U=0`; reading it from ring 3 raises #PF and the process is terminated | `faultkern` (exit 142) |
| Privileged instructions | `cli`, `hlt`, port I/O from ring 3 raise #GP; the process is terminated | `privop cli`, `privop io` (exit 141) |
| NX / W^X | data, stacks, heap and the HHDM are non-executable; kernel code is read-only; user segments get only the permissions their ELF headers request | self-test `VMM` checks kernel heap pages are RW+NX and supervisor-only; the rest is by construction |
| SMEP | the kernel never executes user pages | enabled at boot (`cpuinfo` shows it) |
| SMAP | the kernel never reads/writes user pages except inside the validated copy helpers | enabled at boot |
| CR0.WP | read-only pages are read-only for the kernel too | enabled at boot |
| System call validation | every pointer is checked against the caller's page tables; bad pointers return `EFAULT` | `badptr` |
| Fault containment | a crashing program is killed with status `128 + vector`, reported as "[IMPERIAL SECURITY]", and nothing else is affected | integration "shell survives a crashing user program" |
| Protected tasks | core kernel tasks refuse `kill` ("ACCESS DENIED") | integration test, Fleet Operations |
| Kill restrictions for programs | the `kill` system call only accepts user processes as targets | `badptr` (kill of pid 0 returns `EPERM`) |
| Kernel stack guard pages | a kernel stack overflow faults instead of corrupting memory | design (no test triggers it) |
| Heap integrity | double frees and foreign pointers panic immediately | design; `heap_check` in the self-test |

## What is not protected

* **No users or permissions.** Every program can read, write and delete every
  file, and kill every other user process.
* **Shell commands run in the kernel.** The shell and the desktop are kernel
  threads; their commands (`rm`, `kill`, `http`, ...) run with full privilege.
  Only `/bin` programs are sandboxed.
* **Resource limits.** A program can allocate memory until the system runs low
  (its heap is capped at 1 GiB of address space), and a busy loop competes
  fairly for CPU time but is not limited.
* **`/dev/random` is not cryptographic** (xorshift seeded from the TSC).
* **Network**: no firewall; TCP initial sequence numbers and DNS ids come from
  the same non-cryptographic generator; DNS answers are not validated beyond the
  query id; the stack has had no fuzzing.
* **Parsing of untrusted data** (ELF files, FAT32 images, network packets)
  checks bounds and rejects malformed input where the code was written to
  expect it, but has not been fuzzed.
* **Single CPU** — the kernel relies on disabling interrupts for mutual
  exclusion, which is not valid on multiprocessor systems.
* No ASLR, no stack canaries (`-fno-stack-protector`), no Spectre/Meltdown
  mitigations (no KPTI: the kernel half stays mapped in user address spaces,
  protected only by the U/S bit).

## Reporting

This is a personal project. Security-relevant bugs can be reported as issues
in the repository; please include the VADOS version (`version`) and a serial
log.
