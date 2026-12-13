#!/usr/bin/env python3
"""Inspect a legal X-COM: Enforcer install (GOG or retail CD).

Usage:
    python3 tools/inspect_gamefolder.py "/path/to/X-COM Enforcer"

The script reads the folder only. It prints:

- the top-level folders and the file count in each one,
- the SHA1 sum and size of each executable in System/,
- the number and total size of the Unreal packages.

Put the SHA1 sum of System/XCom.exe into SHA1Database in
SurrealEngine/UE1GameDatabase.h. That makes game detection exact instead of
name based. Do not commit the game files: they are copyrighted.
"""

import hashlib
import os
import sys

PACKAGE_EXT = {'.u', '.utx', '.uax', '.umx', '.unr', '.uax'}


def sha1_of(path):
    h = hashlib.sha1()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def human(n):
    for unit in ('B', 'KB', 'MB', 'GB'):
        if n < 1024 or unit == 'GB':
            return f"{n:.1f} {unit}" if unit != 'B' else f"{n} B"
        n /= 1024.0


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2

    root = os.path.abspath(sys.argv[1])
    if not os.path.isdir(root):
        print(f"error: {root} is not a folder")
        return 2

    print(f"Game folder: {root}\n")

    top = []
    for name in sorted(os.listdir(root)):
        path = os.path.join(root, name)
        if os.path.isdir(path):
            count = 0
            size = 0
            for dirpath, _, files in os.walk(path):
                for f in files:
                    count += 1
                    size += os.path.getsize(os.path.join(dirpath, f))
            top.append((name, count, size))

    if not top:
        print("error: no subfolders. Point the script at the folder that holds System/")
        return 2

    print("Folders:")
    for name, count, size in top:
        print(f"  {name:<20} {count:>5} files  {human(size):>10}")

    system = os.path.join(root, 'System')
    print()
    if not os.path.isdir(system):
        print("warning: no System folder here. Go one level up or down.")
    else:
        exes = sorted(f for f in os.listdir(system) if f.lower().endswith(('.exe', '.dll')))
        print(f"System files (exe/dll): {len(exes)}")
        for f in exes:
            path = os.path.join(system, f)
            size = os.path.getsize(path)
            if f.lower().endswith('.dll'):
                print(f"  {f:<24} {human(size):>10}")
            else:
                print(f"  {f:<24} {human(size):>10}  sha1 {sha1_of(path)}")

        exe = None
        for name in ('XCom.exe', 'Enforcer.exe'):
            path = os.path.join(system, name)
            if os.path.isfile(path):
                exe = path
                break
        print()
        if exe:
            print(f"{os.path.basename(exe)} found. For exact game detection add this line to")
            print("SurrealEngine/UE1GameDatabase.h (SHA1Database):")
            print(f'  {{"{sha1_of(exe)}", KnownUE1Games::XCOM_ENFORCER_420}},')
        else:
            print("warning: System/XCom.exe not found. Check the folder.")

    packages = []
    total = 0
    for dirpath, _, files in os.walk(root):
        for f in files:
            ext = os.path.splitext(f)[1].lower()
            if ext in PACKAGE_EXT:
                path = os.path.join(dirpath, f)
                size = os.path.getsize(path)
                packages.append((f, size))
                total += size

    print(f"\nPackages: {len(packages)} files, {human(total)}")
    for name, size in sorted(packages)[:20]:
        print(f"  {name:<32} {human(size):>10}")
    if len(packages) > 20:
        print(f"  ... and {len(packages) - 20} more")

    print("\nINI files:")
    for dirpath, _, files in os.walk(root):
        for f in sorted(files):
            if f.lower().endswith('.ini'):
                print(f"  {os.path.relpath(os.path.join(dirpath, f), root)}")

    return 0


if __name__ == '__main__':
    sys.exit(main())
