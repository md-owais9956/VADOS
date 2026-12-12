# Filesystems (IMPERIAL ARCHIVES)

## VFS (`kernel/filesystem/vfs.c`)

* **Paths** are normalised lexically against the caller's current directory
  (`vfs_normalize`: `.`, `..`, duplicate slashes; `..` at the root stays at the
  root; maximum length 512).
* **Mounts**: a table of `(path, fstype, root vnode)`; resolution picks the
  longest mount prefix and walks the remaining components with `lookup`.
* **Vnodes** carry a type (file, directory, char device), size, inode number,
  mtime, a reference count and an operations table: `read`, `write`, `lookup`,
  `create`, `unlink`, `readdir`, `truncate`, `release`.
* **Open files** (`struct file`) hold a vnode reference, flags and an offset.
  `O_CREAT`, `O_TRUNC`, `O_APPEND`, `O_DIRECTORY` and the access modes are
  honoured; `lseek` supports `SEEK_SET/CUR/END`.
* **Locking**: one sleeping mutex (the "archive lock") serialises filesystem
  operations. Device files are called without it so a blocking `read` on
  `/dev/tty` does not stall the filesystem.
* Helpers used throughout the kernel: `vfs_read_file`, `vfs_write_file`,
  `vfs_stat`, `vfs_mkdir`, `vfs_unlink`, `vfs_sync_all`.

## ramfs (`/`)

In-memory files (growable buffers) and directories. The initrd is unpacked
into it at boot, so `/bin`, `/etc` and `/docs` live here; `/tmp` is created by
the services start-up. Contents are lost at power-off.

## devfs (`/dev`)

| Node | Behaviour |
|---|---|
| `null` | reads return EOF, writes are discarded |
| `zero` | reads return zeros |
| `random` | xorshift pseudo-random bytes seeded from the TSC — **not** cryptographically secure |
| `tty` | the calling process's terminal (canonical line input with echo) |
| `kmsg` | the kernel log as text |

Device nodes cannot be created or removed (`EROFS`).

## initrd

A POSIX `ustar` archive built by `make` from `initrd/` plus the compiled user
programs, loaded by Limine as a boot module and unpacked through the normal
VFS API (`kernel/filesystem/initrd.c`). Header checksums are verified.

## FAT32 (`/disk`, persistent)

`kernel/filesystem/fat32.c`, on top of the block layer
(`kernel/drivers/storage/blockdev.c`: per-device lock, 128-sector write-through
cache) and the ATA PIO driver.

Supported:

* MBR-partitioned disks (types `0x0B`/`0x0C`) and partitionless "superfloppy" volumes
* reading and writing files through cluster chains, growth and truncation
* long file names (VFAT LFN) for reading and writing, with checksummed 8.3
  aliases; plain 8.3 names keep their case through the NT case flags
* creating and removing directories (non-empty directories are refused)
* creation/modification timestamps from the RTC
* both FAT copies are updated; the FSInfo free-cluster count is maintained

Not supported: FAT12/16, files over 4 GiB, rename inside the filesystem (the
shell's `mv` copies and deletes), file permissions.

The data disk is created by `scripts/make-disk.sh` (`mkfs.fat -F 32`, label
`VADOSDATA`, with `README.TXT`, `ORDERS.TXT` and a `LOGS` directory). Files
written by VADOS are visible to the host with `mtools`
(`mdir -i build/disk.img ::`), and the integration tests run `fsck.fat -n` on a
disk VADOS has written to.

File data, directory entries and FAT updates go straight to the disk
(write-through cache). `sync` (`vfs_sync_all`) additionally rewrites the FSInfo
sector with the current free-cluster count; shutdown, reboot and the settings
and editor "save" actions call it.

## Shell commands

`ls [-l]`, `cd`, `pwd`, `mkdir`, `touch`, `cat`, `rm`, `rmdir`, `cp`, `mv`,
`stat`, `df`, `hexdump`, `write`, `sync`, plus `>` and `>>` redirection.
The Imperial Archives app offers the same operations graphically.
