#!/usr/bin/env python3
"""
gen_symmap.py — Generate a compact binary symbol map from an ELF file.

The output is a binary blob designed to be linked into a .seq_symmap section
for baremetal targets, enabling on-device backtrace symbolication.

Usage:
    python3 gen_symmap.py firmware.elf -o symmap.bin

Then embed into the ELF:
    # Option A: objcopy
    objcopy --add-section .seq_symmap=symmap.bin \\
            --set-section-flags .seq_symmap=alloc,readonly \\
            firmware.elf

    # Option B: linker script (add to SECTIONS)
    .seq_symmap : {
        __seq_symmap_start = .;
        KEEP(*(.seq_symmap))
        __seq_symmap_end = .;
    } > FLASH

Binary format (little-endian):
    Header (12 bytes):
        magic              u32  = 0x53594D53 ("SYMS")
        entry_count        u32
        string_table_off   u32  (offset from blob start)

    Entries (20 bytes each, sorted by addr_start):
        addr_start         u32
        addr_size          u32
        name_off           u32  (offset into string table)
        file_off           u32  (offset into string table)
        line               u32

    String table:
        Packed null-terminated strings.

Requires: pyelftools  (pip install pyelftools)
"""

import argparse
import struct
import sys

SYMMAP_MAGIC = 0x53594D53  # "SYMS"
HEADER_SIZE = 12
ENTRY_SIZE = 20


def main():
    parser = argparse.ArgumentParser(
        description="Generate a compact symbol map from an ELF file."
    )
    parser.add_argument("elf", help="Input ELF file")
    parser.add_argument("-o", "--output", required=True, help="Output binary file")
    parser.add_argument(
        "--with-dwarf",
        action="store_true",
        help="Include DWARF line info (requires debug info in ELF)",
    )
    parser.add_argument(
        "--min-size",
        type=int,
        default=4,
        help="Minimum symbol size to include (default: 4)",
    )
    args = parser.parse_args()

    try:
        from elftools.elf.elffile import ELFFile
    except ImportError:
        print("Error: pyelftools is required. Install with: pip install pyelftools",
              file=sys.stderr)
        sys.exit(1)

    with open(args.elf, "rb") as f:
        elf = ELFFile(f)

        # --- Collect function symbols from .symtab ---
        symtab = elf.get_section_by_name(".symtab")
        if not symtab:
            print("Error: No .symtab section found in ELF", file=sys.stderr)
            sys.exit(1)

        from elftools.elf.constants import SH_FLAGS
        from elftools.elf.sections import SymbolTableSection

        functions = []
        for sym in symtab.iter_symbols():
            # Only include FUNC symbols with nonzero size
            if sym["st_info"]["type"] != "STT_FUNC":
                continue
            size = sym["st_size"]
            if size < args.min_size:
                continue
            addr = sym["st_value"]
            name = sym.name
            if not name or name.startswith("$"):  # skip ARM mapping symbols
                continue
            functions.append((addr, size, name))

        functions.sort(key=lambda x: x[0])

        # --- Optionally collect DWARF line info ---
        line_map = {}  # addr -> (filename, line)
        if args.with_dwarf and elf.has_dwarf_info():
            dwarf = elf.get_dwarf_info()
            for cu in dwarf.iter_CUs():
                line_prog = dwarf.line_program_for_CU(cu)
                if not line_prog:
                    continue
                for entry in line_prog.get_entries():
                    state = entry.state
                    if state and not state.end_sequence:
                        # Get the filename from the file table
                        file_entry = line_prog["file_entry"][state.file - 1]
                        dir_idx = file_entry["dir_index"]
                        if dir_idx > 0:
                            dir_name = line_prog["include_directory"][dir_idx - 1]
                            if isinstance(dir_name, bytes):
                                dir_name = dir_name.decode("utf-8", errors="replace")
                            fname = file_entry.name
                            if isinstance(fname, bytes):
                                fname = fname.decode("utf-8", errors="replace")
                            full_path = f"{dir_name}/{fname}"
                        else:
                            full_path = file_entry.name
                            if isinstance(full_path, bytes):
                                full_path = full_path.decode("utf-8", errors="replace")
                        line_map[state.address] = (full_path, state.line)

    # --- Build string table ---
    string_table = bytearray()
    string_offsets = {}  # string -> offset

    def intern_string(s):
        if s in string_offsets:
            return string_offsets[s]
        off = len(string_table)
        string_offsets[s] = off
        string_table.extend(s.encode("utf-8", errors="replace"))
        string_table.append(0)
        return off

    # Pre-intern empty/unknown strings
    intern_string("<unknown>")

    # --- Build entries ---
    entries = []
    for addr, size, name in functions:
        name_off = intern_string(name)

        # Try to find file/line from DWARF
        file_str = "<unknown>"
        line_num = 0
        if addr in line_map:
            file_str, line_num = line_map[addr]
        else:
            # Try to find the closest line entry within this function's range
            for a in range(addr, addr + min(size, 64)):
                if a in line_map:
                    file_str, line_num = line_map[a]
                    break

        file_off = intern_string(file_str)
        entries.append((addr, size, name_off, file_off, line_num))

    # --- Write binary output ---
    strtab_offset = HEADER_SIZE + len(entries) * ENTRY_SIZE

    with open(args.output, "wb") as out:
        # Header
        out.write(struct.pack("<III", SYMMAP_MAGIC, len(entries), strtab_offset))

        # Entries
        for addr, size, name_off, file_off, line_num in entries:
            out.write(struct.pack("<IIIII", addr, size, name_off, file_off, line_num))

        # String table
        out.write(bytes(string_table))

    total_size = strtab_offset + len(string_table)
    print(f"Generated symbol map: {len(entries)} entries, {total_size} bytes")
    print(f"  String table: {len(string_table)} bytes ({len(string_offsets)} unique strings)")


if __name__ == "__main__":
    main()
