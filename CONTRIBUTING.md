# Contributing to VADOS

## Ground rules

1. **Honesty over appearances.** A feature is "done" only when it works on a
   real code path and a test exercises it. Never print success messages for an
   operation that did not succeed, never fake hardware responses, never mark a
   test as passed without running it. If something is partial, say so in
   `DEVELOPMENT_STATUS.md`.
2. **Original assets only.** No copyrighted logos, film stills, music, sound
   recordings or proprietary artwork. Fonts and code from third parties need a
   compatible license and an entry in `LICENSE`.
3. **The build stays warning-free** with the flags in the Makefile.

## Workflow

```bash
make            # build
make test-unit  # seconds
make selftest   # ~30 s on TCG
make test       # full suite, ~5 minutes on TCG
```

Run the full suite before submitting. If you add a feature, add a check:

* pure library code → `tests/host/test_lib.c`
* kernel subsystems → `kernel/tests/selftest.c` (`check(cond, "GROUP", "what")`)
* user-visible behaviour → `tests/integration/run_tests.py` (serial shell,
  `gui windows`, QEMU input injection, screenshots)

## Code style

* C11 (`gnu11`), 4-space indentation, braces on the same line except for
  function definitions, `snake_case`.
* Kernel code is freestanding: only `kernel/include` headers, no libc.
* Functions that can fail return `0`/a count or a negative errno from
  `kernel/include/abi/vados_abi.h`.
* Shared state: disable interrupts (`irq_save`/`irq_restore`) for short
  sections touched by IRQ handlers; use a mutex for anything that can sleep.
* Log with `klog_ok/info/warn/err`; post user-facing events with `notify_post`.
* Keep comments about *why*, not *what*.

## Adding things

* **Shell command**: add an entry to the table in the right
  `kernel/shell/cmd_*.c`; `help` picks it up.
* **System call**: number and structures in `abi/vados_abi.h`, handler in
  `kernel/syscall/syscall.c` (validate every pointer with the copy helpers),
  wrapper in `userland/libraries/libvados`, documentation in
  `docs/SYSTEM_CALLS.md`.
* **User program**: a `.c` file in `userland/programs/` is built and placed in
  `/bin` automatically.
* **Desktop app**: a file in `gui/applications/` defining a `struct app_def`,
  added to `gui_apps[]` in `terminal.c`.

## Commit messages

Imperative mood, one subject line under 72 characters, a body explaining the
reason for non-trivial changes. Update `CHANGELOG.md` for user-visible changes.
