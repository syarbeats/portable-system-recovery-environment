# Malware signatures for the PSRE scanner (M073)

Signature files in this folder are put on the ISO by `make iso` and loaded by the boot loader as modules
(one `module_path:` line per file is added to the ISO's `limine.conf` automatically). Use another folder with
`make iso SIGNATURES_DIR=path`.

PSRE reads ClamAV's text formats:

| File          | Contents                                  | Line format                           |
|---------------|-------------------------------------------|---------------------------------------|
| `.hdb` `.hdu` | whole-file MD5                            | `MD5:FileSize:Name`                   |
| `.hsb` `.hsu` | whole-file SHA-1 or SHA-256               | `Hash:FileSize:Name`                  |
| `.mdb` `.mdu` | MD5 of one PE (Windows program) section   | `SectionSize:MD5:Name`                |
| `.msb` `.msu` | SHA-1/SHA-256 of one PE section           | `SectionSize:Hash:Name`               |
| `.ndb` `.ndu` | byte patterns                             | `Name:Target:Offset:HexSignature`     |
| `.fp` `.sfp`  | allow list (never reported)               | like `.hdb` / `.hsb`                  |
| `.ign2`       | signature names to ignore                 | `Name`                                |

`FileSize` may be `*`. Lines starting with `#` are comments. Details: docs/M073_MALWARE_SCANNER.md.

## Using the ClamAV databases

On a Linux PC with internet access: `sudo apt install clamav && sudo freshclam`, then

    tools/clamav_import.sh /var/lib/clamav/main.cvd /var/lib/clamav/daily.cvd
    make iso

The full set needs 1-2 GiB of RAM in PSRE (`make run QEMU_MEMORY=3G` in QEMU). Without rebuilding the ISO you
can also copy the files to a USB stick or any drive and load them in PSRE with `scan load E:\clamav`.
ClamAV's logical (`.ldb`), YARA, container, icon and bytecode signatures are not supported, so PSRE detects
part of what ClamAV detects. The ClamAV signatures are published by Cisco Talos under their own terms.

## Your own signatures

A file `my.ndb` with the line

    My.Test.Pattern:0:*:48656c6c6f20576f726c64

reports every file containing "Hello World" (`printf 'Hello World' | od -An -tx1 | tr -d ' \n'` gives the
hex). A file `my.hsb` with `sha256:size:Name` lines (from `sha256sum` and `stat -c %s`) reports exact files.
