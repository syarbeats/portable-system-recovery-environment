# Build 4.9.30 — NTFS read-only support
New M071: a read-only NTFS engine (fragmented files, attribute lists, large directories, sparse and LZNT1-compressed
data, long and DOS names) and a partition scanner (whole disk, MBR, MBR logical, GPT). mount/cd/ls/cat/stat/crc32/
recover/queue-add, the File Explorer and the Recovery Manager work on NTFS as well as FAT32. New `volumes` and
`mount N` commands; `make test-m071`. See CHANGELOG.md and docs/M071_NTFS.md for details.
