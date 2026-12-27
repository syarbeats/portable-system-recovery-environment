# PSRE — Portable System Recovery Environment

Integrated Build 4.9.15 — M001–M058

PSRE is a freestanding, x86_64 recovery operating environment that provides read-only storage access, FAT32 filesystem recovery tools, USB and HID support, and a graphical desktop for diagnosing and recovering data from storage devices. It is designed to run as a bootable ISO in UEFI or BIOS environments and can be tested directly in QEMU. This project is a way to learn how an operating system works, especially since operating systems are often considered one of the least favorite subjects among Informatics students. I am motivated to develop this project to help students learn about operating systems and bridge the gap between the theoretical knowledge they gain in college and its practical implementation through real-world coding.

<img width="1047" height="855" alt="image" src="https://github.com/user-attachments/assets/4cce5343-5ee6-4570-a92d-1ee6009f6b0d" />

<img width="1257" height="896" alt="image" src="https://github.com/user-attachments/assets/6a2e6e5d-9cd3-4ede-80e7-01ae919caea8" />

<img width="1032" height="781" alt="image" src="https://github.com/user-attachments/assets/8bbc56e3-e112-4b95-b4c9-b1a771980e22" />

<img width="1025" height="836" alt="image" src="https://github.com/user-attachments/assets/85d1120e-6e61-43f3-b7cc-aa040dff93dc" />


![alt text](image.png)

## Build

Requires x86_64-elf-gcc, x86_64-elf-g++, GNU binutils, NASM, Limine binaries, and xorriso.

```sh
make
make iso
make run
make test-m058
```

## Creating a Virtual Disk

PSRE supports SATA disks (AHCI controllers, as found on modern PCs) and legacy IDE ATA PIO disks containing FAT32 or NTFS volumes. Disk access is read-only. Use a raw disk image: the Makefile attaches it with format=raw,if=ide (IDE), or on an AHCI controller with QEMU_SATA_DISK (SATA). A volume can be placed directly at LBA 0 (no partition table), in an MBR primary or logical partition, or in a GPT partition; on SATA, disks and partitions beyond 128 GiB are supported.

The following example creates a FAT32 virtual disk directly at LBA 0 on Linux:

```sh
mkdir -p build
truncate -s 64M build/psre-disk.img
mkfs.fat -F32 -n PSRE build/psre-disk.img
```

To add a test file using the 8.3 filename convention without mounting the disk, install mtools and run:

```sh
printf 'Hello from PSRE\n' >/tmp/README.TXT
mcopy -i build/psre-disk.img /tmp/README.TXT ::/README.TXT
```

Alternatively, create a virtual disk with an MBR partition:

```sh
truncate -s 64M build/psre-disk.img
parted -s build/psre-disk.img mklabel msdos mkpart primary fat32 1MiB 100%
sudo losetup --find --partscan --show build/psre-disk.img
```

Record the loop-device path printed by the command, for example /dev/loop0. Format the first partition (/dev/loop0p1) with mkfs.fat -F32 -n PSRE /dev/loop0p1, add any required files, and detach the loop device:

```sh
sudo mkfs.fat -F32 -n PSRE /dev/loop0p1
sudo mount /dev/loop0p1 /mnt
sudo sh -c "printf 'Hello from PSRE\n' >/mnt/README.TXT"
sudo umount /mnt
sudo losetup -d /dev/loop0
```

Attaching a Virtual Disk While Running in QEMU

Build the ISO and attach the disk using the QEMU_DISK variable:

make run QEMU_DISK=./build/psre-disk.img

The Makefile passes the following disk option to QEMU:

-drive file=./build/psre-disk.img,format=raw,if=ide

To attach the same image as a SATA disk on an AHCI controller instead:

make run QEMU_SATA_DISK=./build/psre-disk.img

(On `-M q35`, `if=ide` disks are also attached to the built-in ICH9 AHCI controller.) The `sata-info` console command lists AHCI controllers and SATA disks; SATA disks appear as storage devices 4-7 in `info`.

Additional QEMU options can be provided through QEMU_EXTRA, for example:

make run QEMU_DISK=./build/psre-disk.img QEMU_EXTRA="-rtc base=utc"

After QEMU boots and the PSRE:/# serial prompt appears, inspect and mount the disk with the following commands:

```sh
info
mount
ls
cat README.TXT
```

PSRE also detects FAT32 and NTFS volumes during boot through storage initialization. In the graphical desktop, open File Explorer (PSRE menu -> File Explorer) and double-click a drive under This PC; it is mounted read-only and opened. USB sticks formatted FAT32 are the exception: Copy & Paste can write to them (see below).

### File Explorer

The File Explorer works like the Windows File Explorer: Back/Forward/Up/Refresh, a breadcrumb address bar (click a segment, or click the empty part to type a path such as `C:\Users\Public`), a search box that filters the current folder, a navigation pane with This PC, the drives and the recovery queue, and a details list (Name, Type, Size) that sorts when you click a column header. Double-click opens a folder or drive, right-click opens a context menu, and the keyboard works as in Windows (arrows, Enter, Backspace, Alt+Left/Right, F5, Ctrl+L, Ctrl+F). The command bar's Recover (copy to RAM) and Add to queue work on files up to 128 KB; nothing is ever written to the source disk. See docs/M042_ARCHITECTURE.md.

### NTFS (Windows) disks

PSRE reads NTFS volumes, for example a Windows system disk, without ever writing to them. To try it with a virtual GPT disk on Linux (`sudo apt install ntfs-3g fdisk`): format the NTFS volume as its own file, put a file on it, then copy it into partition 1 of a GPT disk image:

```sh
mkdir -p build
truncate -s 254M build/ntfs-part.img
mkntfs -q -F -f -L DATA build/ntfs-part.img
sudo mkdir -p /mnt/ntfs && sudo ntfs-3g build/ntfs-part.img /mnt/ntfs
echo "Hello from NTFS" | sudo tee "/mnt/ntfs/Long name.txt" > /dev/null
sudo umount /mnt/ntfs
truncate -s 256M build/ntfs-disk.img
printf 'label: gpt\nstart=2048, size=520192, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7\n' | sfdisk -q build/ntfs-disk.img
dd if=build/ntfs-part.img of=build/ntfs-disk.img bs=1M seek=1 conv=notrunc status=none
make run QEMU_SATA_DISK=./build/ntfs-disk.img
```

Then, at the `PSRE:/#` prompt (or in the desktop terminal, Ctrl+Alt+T):

```sh
volumes             # list FAT32/NTFS volumes; the default is marked
mount               # mount the largest data volume (not the EFI System or Windows Recovery partition)
mount 2             # or mount volume 2 from the list
ls
cat Long name.txt   # long names and spaces work (DOS 8.3 aliases also work where Windows created them)
info                # NTFS label, version, cluster size, clean/dirty state
```

NTFS notes: fragmented, sparse and NTFS-compressed (LZNT1) files are read; EFS-encrypted files and Windows CompactOS (WOF) compressed system files are reported as unsupported rather than read wrongly. Names are shown in ASCII, with `?` for other characters (type `?` to match them). A volume left "dirty" by Windows Fast Startup mounts with a warning. See docs/M071_NTFS.md.

Compatibility notes:

    Ensure the image is in raw format; QCOW2 images are not supported by QEMU_DISK.
    Use FAT32 or NTFS with 512-byte sectors.
    FAT32 file names are 8.3 names such as README.TXT; NTFS long names are supported.
    ATA PIO/IDE and SATA (AHCI) disks are supported. NVMe is not currently supported.
    USB Mass Storage can also provide a FAT32 or NTFS volume through the usb-mount command. This is separate from the IDE disk attached by QEMU_DISK.

See the M006 test plan for mounting behavior and M007 troubleshooting if a volume cannot be found or read.
M058

M058 adds a read-only xHCI/HID endpoint audit. It preserves the established Desktop startup and event-loop path. A successful desktop boot does not imply keyboard/mouse input is working; confirm Transfer Event completions and M030 input counters on the target machine.

See docs/INTEGRATION_M001_M058.md and docs/M058_* for scope and validation limits.

## Clock and time zone

The clock at the right end of the taskbar shows the current time and date, read from the PC's CMOS real-time clock (PSRE never changes it). Click it for a calendar. The RTC holds local time on PCs that run Windows and usually UTC on Linux-only PCs; if the time is off by your UTC offset, set the time zone:

```
timezone +07:00      # in the PSRE terminal or serial console (until reboot)
date                 # show date, time, time zone and RTC details
```

To make it permanent, build with `make PSRE_TZ=+07:00 iso`, or put `cmdline: tz=+07:00` in `limine.conf`. `make run` starts QEMU with `-rtc base=localtime`, so the clock matches your computer with the default setting; `make run QEMU_RTC="-rtc base=utc" PSRE_TZ=+07:00` simulates a UTC clock. See docs/M072_CLOCK.md.

## Network (wired Ethernet)

PSRE drives the Realtek RTL8111/8168 Gigabit Ethernet chip found on most PC motherboards (PCI 10EC:8168; also 8161, 8169) and has a small IPv4 stack: DHCP, ping, DNS, TCP and HTTP downloads. Networking stays off until you start it, and PSRE runs no server. In the Terminal:

```
net up                              # get an address from the router (DHCP)
ping 8.8.8.8
nslookup example.com
http http://example.com/            # show a page (http:// only; no HTTPS yet)
wget http://example.com/file.zip    # save onto the USB stick (FAT32)
```

`make run` includes QEMU's RTL8139 (driven by the same code) on QEMU's user network; the host is 10.0.2.2. Details and limits: docs/M078_NETWORK.md.

## Copy files to a USB stick

PSRE can copy files and whole folders from the PC's drives onto a **USB stick formatted FAT32**, the only kind of drive it writes to (the PC's disks stay read-only). In File Explorer, select files on a drive and choose **Copy** (Ctrl+C; Ctrl+click and Shift+click select several, Ctrl+A all), open the stick under This PC and choose **Paste** (Ctrl+V). A panel shows the progress and can cancel. On the stick, **New folder** (Ctrl+Shift+N) and **Delete** (Del, after a confirmation) work too. Nothing on the stick is replaced: an existing name gets " (2)", an existing folder is merged. The stick is found automatically when it is plugged in, before or after boot.

```
copy "/Users/bob/Documents"   # terminal: put paths of the open drive on the clipboard
mount 2                       # open the stick (see 'volumes'), then:
paste /Backup                 # paste status | paste stop; also mkdir PATH, del PATH, clip
```

To try it in QEMU: `./tools/make_usb_stick.sh build/psre-usb.img && make run QEMU_USB_DISK=./build/psre-usb.img` (add a disk with `QEMU_DISK=` or `QEMU_SATA_DISK=` to copy from). Details and limits: docs/M076_COPY_PASTE.md.

## Malware scan (offline)

PSRE can check a PC's drives for malware while Windows is not running, so malware cannot hide or protect itself. It only reads the disk: nothing is deleted, moved or changed. Open **Malware Scan** (red shield on the desktop, taskbar or Start menu) and choose:

* **Quick scan**: autostart entries (registry Run keys of the PC and every user, Winlogon, Image File Execution Options, scheduled tasks, Startup folders, hosts file) and the folders malware uses (Temp, Downloads, Desktop, AppData, ProgramData, Public, Recycle Bin, drive root);
* **Full scan**: every file; **Scan folder**: the folder typed in the Folder box; **All drives**: every internal drive.

Each file is checked against known-malware signatures (MD5/SHA-1/SHA-256 file hashes, PE section hashes, byte patterns: ClamAV's formats) and heuristics (`invoice.pdf.exe`, programs disguised as documents, programs in Startup/Temp/AppData, suspicious program structure, autorun.inf). Findings are sorted by severity; click one for the reason and its SHA-256. In the terminal or serial console:

```
scan quick            # or: scan full, scan folder C:\Users\bob\Downloads, scan quick all
scan status           # progress
scan results          # findings (medium and high; 'scan results all' for everything)
scan load E:\clamav   # load signature files from a drive
scan db               # loaded signatures
```

Only the harmless EICAR test file is built in as "known malware". For real signatures put ClamAV's databases on the ISO (`tools/clamav_import.sh /var/lib/clamav/main.cvd /var/lib/clamav/daily.cvd && make iso`, needs 1-2 GiB RAM in PSRE) or load them at run time; see signatures/README.md. To try it without any real malware: `sudo ./tools/make_scan_test_disk.sh && make run QEMU_SATA_DISK=./build/psre-scan-test.img`. Details and limits: docs/M073_MALWARE_SCANNER.md.
