# Nano 4G storage

The Nano exposes its FAT32 media volume in Linnet Disk Mode. The internal
flash uses 4 KiB pages and 128 pages per physical block. Its logical mapping
includes the Apple VSVFL/Whimory base and log mappings. Linnet's native
write-ahead journal records changes and recovers the committed view before
making the volume writable. The [hardware inventory](nand.toml) describes the
flash families and distinguishes inspected geometry from write eligibility.

## Reads and writes

The [mapper](bootstrap/nand_volume.c) reconstructs logical reads. The
[journal](bootstrap/native_wal_io.c) tracks DATA space for file contents and
HEAD space for committing metadata. Media Manager checks both before writing
through the [native file copier](../../tools/content/native_copy.py). Complete
aligned 2 MiB groups can be promoted to the map directly. The allocator reuses
verified erase reads and records freed space in the next ordinary HEAD.
