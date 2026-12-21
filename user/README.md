# DiskFS user programs

`scripts/user_build.py` links each `user/*.c` other than `start.c` with the
shared startup object as a separate `/bin/<name>.elf`. The image builder
provisions those files on DiskFS. **`dfs format erase` erases all files, including
`/bin` and the `usertest` fixtures.** Stop the VM and rebuild the image to
restore the bundled programs. There is no embedded or flat-binary fallback.

Try these before formatting, using a disposable path for the write test:

```text
run hello
run /bin/hello.elf demo
run upper hello os
run wc hello  os
run mem
run ipc
run write /note.txt hello disk
run read /note.txt
dfs cat /note.txt
run /note.txt
usertest
run clock
ps
```

`run mem` checks zeroing and release. `run ipc` exchanges ping/pong with
`/bin/child.elf` and waits for status 42. `/note.txt` is text, so executing it
must report `Invalid ELF`. `usertest` runs two instances of `private.elf` and
checks a supervisor-page fault in `fault.elf` and frame reclamation. Stop the
background clock with `kill <id>` using the ID printed at launch.

## ABI and limits

- Implement `int main(void)` with `user/lib.h`. `arguments` is a writable,
  NUL-terminated string (127 bytes maximum before the terminator). See
  `user/abi.h` for the `int 0x80` register convention and call numbers.
- Executables are static little-endian i386 ELF32 `ET_EXEC`, at most 65536
  bytes and 32 program headers. Place ascending, page-disjoint `PT_LOAD`
  segments in `[0x00400000, 0x007fb000)`. Entry must be file-backed and
  executable. Writable executable segments are rejected; non-PAE i386 paging
  enforces read-only pages but has no NX bit. The 16 KiB stack has a guard
  page. Floating-point and SIMD contexts are not supported.
- Foreground jobs have a three-second PIT budget, checked between requests.
  The waiting shell handles DiskFS synchronously; an in-flight operation may
  run to the driver's timeout. Background clock jobs can only query PID and
  ticks, sleep, or exit.
- `read_file` and `write_file` transfer whole files up to 65536 bytes,
  including embedded NULs. Reads use DiskFS paths and require enough buffer
  space. Writes can create or replace only the explicitly granted file outside
  `/bin`. `run write <path> <text>` grants that path. For another executable,
  use `run /my.elf +/target args`; the program receives `/target args`.
  Children cannot write files. Console output is limited to 512 bytes per job;
  `run read` displays a printable preview, not a binary dump.
- `allocate(bytes)` returns zeroed pages or null. Pass the exact returned
  base to `release`. The job root can `spawn(path,text)` and `wait_child(pid)`
  for direct children only. Wait returns the exit byte, -2 for a child fault,
  or -1 for an invalid child. Parent and child can `send` and `receive` 1 to
  128 bytes. Each inbox holds one message; send fails when full. Receive
  before waiting. Root exit, fault or timeout reclaims all remaining children.
