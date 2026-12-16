#!/usr/bin/env python3
"""Writes a fake, harmless "infected Windows" folder tree for testing the M073 malware scanner.

Nothing here is real malware: the "programs" are tiny PE files that do nothing, the only signature
sample is the standard EICAR anti-virus test file, and the registry hives come from make_hive.py.

usage: make_samples.py OUTPUT_DIR SIGNATURE_DIR
  OUTPUT_DIR     receives the drive contents (Windows, Users, ProgramData, ...)
  SIGNATURE_DIR  receives test signature files (psre-test.ndb/.hsb/.fp) matching some samples
Prints the expected findings (severity, name, path) to stdout.
"""
import gzip
import hashlib
import os
import random
import struct
import subprocess
import sys

EICAR = rb"X5O!P%@AP[4\PZX54(P^)7CC)7}$EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*"
HERE = os.path.dirname(os.path.abspath(__file__))


def pe(sections=((".text", 0x60000020), (".data", 0xC0000040)), payload=b"", entry_rva=0x1000):
    """A minimal PE32 file: headers, a section table and small zero-filled sections."""
    dos = bytearray(0x80)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, 0x80)
    n = len(sections)
    coff = struct.pack("<4sHHIIIHH", b"PE\0\0", 0x14C, n, 0, 0, 0, 0xE0, 0x0102)
    opt = bytearray(0xE0)
    struct.pack_into("<H", opt, 0, 0x10B)  # PE32
    struct.pack_into("<I", opt, 16, entry_rva)
    struct.pack_into("<I", opt, 28, 0x400000)  # image base
    struct.pack_into("<II", opt, 32, 0x1000, 0x200)  # alignments
    table = b""
    raw = 0x400
    for i, (name, chars) in enumerate(sections):
        table += struct.pack("<8sIIIIIIHHI", name.encode()[:8], 0x200, 0x1000 * (i + 1), 0x200, raw, 0, 0, 0, 0,
                             chars)
        raw += 0x200
    head = bytes(dos) + coff + bytes(opt) + table
    head += b"\0" * (0x400 - len(head))
    body = bytearray(0x200 * n)
    body[0:len(payload)] = payload
    return head + bytes(body)


def task_xml(command, arguments):
    xml = ('<?xml version="1.0" encoding="UTF-16"?>\r\n'
           '<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">\r\n'
           '  <Actions Context="Author">\r\n    <Exec>\r\n'
           f'      <Command>{command}</Command>\r\n'
           f'      <Arguments>{arguments}</Arguments>\r\n'
           '    </Exec>\r\n  </Actions>\r\n</Task>\r\n')
    return b"\xff\xfe" + xml.encode("utf-16-le")


def write(root, rel, data):
    path = os.path.join(root, *rel.split("/"))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    return path


def main(out, sigs):
    random.seed(73)
    os.makedirs(out, exist_ok=True)
    os.makedirs(sigs, exist_ok=True)
    expected = []

    def expect(sev, name, rel):
        expected.append((sev, name, "C:\\" + rel.replace("/", "\\")))

    # registry hives (built with libhivex; python3.12 has the bindings on Ubuntu 24.04)
    # PSRE_HIVES=prebuilt: use the hives committed next to this script (no libhivex needed)
    prebuilt = os.environ.get("PSRE_HIVES") == "prebuilt"
    for kind, rel in (("software", "Windows/System32/config/SOFTWARE"), ("ntuser", "Users/bob/NTUSER.DAT")):
        path = os.path.join(out, *rel.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        if prebuilt:
            with gzip.open(os.path.join(HERE, kind + ".hive.gz"), "rb") as src, open(path, "wb") as dst:
                dst.write(src.read())
            continue
        py = "python3.12" if os.path.exists("/usr/bin/python3.12") else "python3"
        subprocess.run([py, os.path.join(HERE, "make_hive.py"), kind, path], check=True)
    expected += [
        ("Info", "PSRE.Autostart.Run", "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run\\SecurityHealth"),
        ("High", "PSRE.Autostart.SuspiciousRun", "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run\\Updater"),
        ("Info", "PSRE.Autostart.Run", "HKLM\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run\\Vendor Tool"),
        ("High", "PSRE.Autostart.WinlogonShell", "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon\\Shell"),
        ("High", "PSRE.Autostart.IFEOBackdoor",
         "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\sethc.exe\\Debugger"),
        ("Info", "PSRE.Autostart.Run", "HKU\\bob\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\\OneDrive"),
        ("Medium", "PSRE.Autostart.SuspiciousRun", "HKU\\bob\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\\syshelper"),
    ]

    write(out, "Windows/System32/notepad.exe", pe())
    write(out, "Windows/System32/Tasks/Microsoft/Windows/Defrag/ScheduledDefrag",
          task_xml("%windir%\\system32\\defrag.exe", "-c -h -o"))
    write(out, "Windows/System32/Tasks/OneDrive Standalone Update",
          task_xml("powershell.exe", "-NoProfile -WindowStyle Hidden -enc SQBFAFgA"))
    expect("High", "PSRE.Autostart.ScheduledTask", "Windows/System32/Tasks/OneDrive Standalone Update")
    write(out, "Windows/System32/drivers/etc/hosts",
          b"# Copyright (c) Microsoft Corp.\r\n127.0.0.1 localhost\r\n::1 localhost\r\n"
          b"127.0.0.1 update.avast.com\r\n0.0.0.0 www.virustotal.com\r\n")
    expect("Medium", "PSRE.Heur.HostsRedirect", "Windows/System32/drivers/etc/hosts")
    write(out, "Windows/Temp/setup_tmp.exe", pe())
    expect("Low", "PSRE.Heur.ExecutableInTemp", "Windows/Temp/setup_tmp.exe")

    write(out, "Users/bob/Downloads/eicar.com", EICAR)
    expect("High", "Eicar-Test-Signature", "Users/bob/Downloads/eicar.com")
    write(out, "Users/bob/Downloads/eicar_copy.txt", EICAR + b"\r\n\r\n")
    expect("High", "Eicar-Test-Signature.Body", "Users/bob/Downloads/eicar_copy.txt")
    write(out, "Users/bob/Downloads/invoice.pdf.exe", pe())
    expect("High", "PSRE.Heur.DoubleExtension", "Users/bob/Downloads/invoice.pdf.exe")
    write(out, "Users/bob/Downloads/report.pdf", pe())
    expect("High", "PSRE.Heur.DisguisedExecutable", "Users/bob/Downloads/report.pdf")
    write(out, "Users/bob/Downloads/holiday.jpg          .scr", pe())
    expect("High", "PSRE.Heur.HiddenExtension", "Users/bob/Downloads/holiday.jpg          .scr")
    write(out, "Users/bob/Documents/notes.txt", b"Shopping list: milk, bread.\r\n")
    write(out, "Users/bob/AppData/Roaming/syshelper.exe", pe())
    expect("Medium", "PSRE.Heur.ExecutableInAppDataRoot", "Users/bob/AppData/Roaming/syshelper.exe")
    startup = "Users/bob/AppData/Roaming/Microsoft/Windows/Start Menu/Programs/Startup/"
    write(out, startup + "update.vbs", b'CreateObject("WScript.Shell").Run "cmd /c echo hi"\r\n')
    expect("Medium", "PSRE.Heur.StartupProgram", startup + "update.vbs")
    write(out, startup + "OneNote.lnk", b"L\0\0\0" + b"\0" * 72)
    expect("Info", "PSRE.Autostart.StartupFolder", startup + "OneNote.lnk")
    big = random.randbytes(20 * 1024 * 1024)
    write(out, "Users/bob/AppData/Local/Temp/big.bin", big)
    expect("High", "PSRE.Test.BigFile", "Users/bob/AppData/Local/Temp/big.bin")
    dropper = pe(payload=b"\x90\x90PSRE-TEST-DROPPER-PATTERN\xcc\xcc")
    write(out, "Users/bob/AppData/Local/Temp/dropper.exe", dropper)
    expect("High", "PSRE.Test.Dropper", "Users/bob/AppData/Local/Temp/dropper.exe")
    allowed = pe(payload=b"PSRE-TEST-DROPPER-PATTERN but on the allow list")
    write(out, "Users/bob/Downloads/allowed.exe", allowed)
    write(out, "ProgramData/svchost32.exe", pe())
    expect("Medium", "PSRE.Heur.ExecutableInAppDataRoot", "ProgramData/svchost32.exe")
    write(out, "Users/Public/Libraries/run.bat", b"@echo off\r\nstart C:\\ProgramData\\svchost32.exe\r\n")
    expect("Medium", "PSRE.Heur.ExecutableInPublic", "Users/Public/Libraries/run.bat")
    write(out, "autorun.inf", b"[autorun]\r\nopen=setup.exe\r\nicon=setup.exe,0\r\n")
    expect("Medium", "PSRE.Heur.AutorunInf", "autorun.inf")
    write(out, "Program Files/Vendor/tool.exe",
          pe(sections=(("UPX0", 0xE0000080), ("UPX1", 0xE0000040)), entry_rva=0x2000))
    expect("Low", "PSRE.Heur.SuspiciousPE", "Program Files/Vendor/tool.exe")

    with open(os.path.join(sigs, "psre-test.ndb"), "w") as f:
        f.write("# test pattern: only in PE files\n")
        f.write("PSRE.Test.Dropper:1:*:" + b"PSRE-TEST-DROPPER-PATTERN".hex() + "\n")
        f.write("PSRE.Test.Unsupported:3:*:3c736372697074\n")
    with open(os.path.join(sigs, "psre-test.hsb"), "w") as f:
        f.write("%s:%d:PSRE.Test.BigFile\n" % (hashlib.sha256(big).hexdigest(), len(big)))
    with open(os.path.join(sigs, "psre-test.fp"), "w") as f:
        f.write("%s:%d:allowed.exe\n" % (hashlib.md5(allowed).hexdigest(), len(allowed)))
    for sev, name, path in expected:
        print("%s\t%s\t%s" % (sev, name, path))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
