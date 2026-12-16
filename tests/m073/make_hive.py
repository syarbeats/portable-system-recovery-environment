#!/usr/bin/env python3
"""Builds small Windows registry hives (regf) for the M073 tests.

A minimal empty hive (root key + security cell) is written by hand, then libhivex (an independent regf
implementation, package python3-hivex) adds the keys and values, so the scanner's reader is tested
against hives written by other software, not only by this script.

usage: make_hive.py software|ntuser OUTPUT
"""
import struct
import sys


def empty_hive(path, root_name=b"ROOT"):
    bin_size = 4096
    cells = bytearray()

    def cell(data):
        nonlocal cells
        size = len(data) + 4
        size = (size + 7) & ~7
        off = len(cells) + 32  # relative to the first bin (bin header is 32 bytes)
        cells += struct.pack("<i", -size) + data + b"\0" * (size - 4 - len(data))
        return off

    # security descriptor: self-relative, no owner/group/DACL/SACL
    sd = struct.pack("<BBHIIII", 1, 0, 0x8004, 0, 0, 0, 0)
    nk_off_guess = 32  # root key goes first
    nk_len = 0x4C + len(root_name)
    nk_cell = (nk_len + 4 + 7) & ~7
    sk_off = 32 + nk_cell
    nk = bytearray(b"nk")
    nk += struct.pack("<H", 0x2C)  # hive entry | no delete | ASCII name
    nk += struct.pack("<Q", 0)  # timestamp
    nk += struct.pack("<I", 0)  # access bits
    nk += struct.pack("<I", 0xFFFFFFFF)  # parent
    nk += struct.pack("<II", 0, 0)  # subkeys, volatile subkeys
    nk += struct.pack("<II", 0xFFFFFFFF, 0xFFFFFFFF)  # subkey lists
    nk += struct.pack("<II", 0, 0xFFFFFFFF)  # values, value list
    nk += struct.pack("<I", sk_off)  # security
    nk += struct.pack("<I", 0xFFFFFFFF)  # class name
    nk += struct.pack("<IIIII", 0, 0, 0, 0, 0)  # max lengths, workvar
    nk += struct.pack("<HH", len(root_name), 0)
    nk += root_name
    assert cell(bytes(nk)) == nk_off_guess
    sk = b"sk" + struct.pack("<HIIII", 0, sk_off, sk_off, 1, len(sd)) + sd
    assert cell(sk) == sk_off
    free = bin_size - 32 - len(cells)
    cells += struct.pack("<i", free) + b"\0" * (free - 4)
    hbin = b"hbin" + struct.pack("<III", 0, bin_size, 0) + b"\0" * 16
    data = hbin + bytes(cells)
    assert len(data) == bin_size
    base = bytearray(4096)
    base[0:4] = b"regf"
    struct.pack_into("<II", base, 4, 1, 1)  # sequence numbers
    struct.pack_into("<IIII", base, 0x14, 1, 3, 0, 1)  # major, minor, type, format
    struct.pack_into("<II", base, 0x24, nk_off_guess, bin_size)
    struct.pack_into("<I", base, 0x2C, 1)
    csum = 0
    for i in range(0, 0x1FC, 4):
        csum ^= struct.unpack_from("<I", base, i)[0]
    struct.pack_into("<I", base, 0x1FC, csum)
    with open(path, "wb") as f:
        f.write(bytes(base) + data)


def build(kind, path):
    import hivex  # python3-hivex

    empty_hive(path)
    h = hivex.Hivex(path, write=True)

    def key(path_parts):
        node = h.root()
        for part in path_parts:
            child = h.node_get_child(node, part)
            node = child if child else h.node_add_child(node, part)
        return node

    def sz(name, text, t=1):
        return {"key": name, "t": t, "value": (text + "\0").encode("utf-16-le")}

    if kind == "software":
        run = key(["Microsoft", "Windows", "CurrentVersion", "Run"])
        h.node_set_values(run, [
            sz("SecurityHealth", "%windir%\\system32\\SecurityHealthSystray.exe", 2),
            sz("Updater", "powershell.exe -nop -w hidden -enc SQBFAFgAIAAoAE4AZQB3AC0ATwBiAGoAZQBjAHQAKQA="),
        ])
        key(["Microsoft", "Windows", "CurrentVersion", "RunOnce"])
        winlogon = key(["Microsoft", "Windows NT", "CurrentVersion", "Winlogon"])
        h.node_set_values(winlogon, [
            sz("Shell", "explorer.exe, C:\\ProgramData\\svchost32.exe"),
            sz("Userinit", "C:\\Windows\\system32\\userinit.exe,"),
        ])
        ifeo = key(["Microsoft", "Windows NT", "CurrentVersion", "Image File Execution Options", "sethc.exe"])
        h.node_set_values(ifeo, [sz("Debugger", "C:\\Windows\\System32\\cmd.exe")])
        key(["Microsoft", "Windows NT", "CurrentVersion", "Image File Execution Options", "notepad.exe"])
        wow = key(["WOW6432Node", "Microsoft", "Windows", "CurrentVersion", "Run"])
        h.node_set_values(wow, [sz("Vendor Tool", "\"C:\\Program Files (x86)\\Vendor\\tool.exe\" /tray")])
        for i in range(300):  # enough sibling keys for multi-entry subkey lists
            key(["Microsoft", "Filler%03d" % i])
    else:
        run = key(["Software", "Microsoft", "Windows", "CurrentVersion", "Run"])
        h.node_set_values(run, [
            sz("OneDrive", "\"C:\\Users\\bob\\AppData\\Local\\Microsoft\\OneDrive\\OneDrive.exe\" /background"),
            sz("syshelper", "C:\\Users\\bob\\AppData\\Roaming\\syshelper.exe"),
        ])
    h.commit(path)


if __name__ == "__main__":
    build(sys.argv[1], sys.argv[2])
