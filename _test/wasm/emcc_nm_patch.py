"""
Monkey-patch for emscripten 3.1.5 building.parse_llvm_nm_symbols.

The stock parser assumes llvm-nm addresses are always 8 hex chars wide,
which breaks on newer llvm-nm output. This patch splits on whitespace
instead of fixed offsets.

Usage from Makefile:
    python3 emcc_nm_patch.py em++ [args...]
"""

import sys, os

# Locate emscripten
EMSCRIPTEN_ROOT = os.environ.get("EMSCRIPTEN", "/usr/share/emscripten")
sys.path.insert(0, EMSCRIPTEN_ROOT)

# Patch before anything imports building
import tools.building as building

_original_parse = building.parse_llvm_nm_symbols

def patched_parse_llvm_nm_symbols(output):
    output = output.replace('\\\\', '\\')
    symbols = {}
    for line in output.split('\n'):
        entry_pos = line.rfind(':')
        if entry_pos < 0:
            continue

        filename_pos = line.rfind(':', 0, entry_pos)
        if filename_pos < 0 or line[filename_pos + 1] in '/\\':
            filename_pos = entry_pos

        filename = line[:filename_pos]
        remainder = line[entry_pos + 1:].strip()
        parts = remainder.split()
        if len(parts) < 2:
            continue

        # parts is either ["addr", "status", "symbol"] or ["status", "symbol"]
        if len(parts) >= 3 and len(parts[0]) >= 1 and parts[0][0] not in 'ABCDGINRSTUVW' + 'abcdginrstuvw':
            # Has address prefix
            status = parts[1]
            symbol = parts[2]
        else:
            status = parts[0]
            symbol = parts[1] if len(parts) > 1 else ''

        if filename not in symbols:
            symbols.setdefault(filename, {
                'defs': set(),
                'undefs': set(),
                'commons': set(),
                'parse_error': False
            })
        record = symbols[filename]
        if status == 'U':
            record['undefs'] |= {symbol}
        elif status == 'C':
            record['commons'] |= {symbol}
        elif status == status.upper():
            record['defs'] |= {symbol}
    return symbols

building.parse_llvm_nm_symbols = patched_parse_llvm_nm_symbols

# Now run the actual emscripten tool
tool = sys.argv[1]  # "em++" or "emcc"
sys.argv = sys.argv[1:]  # shift off "python3 emcc_nm_patch.py"

# Import emcc and invoke it directly.  em++ is just emcc with run_via_emxx.
import emcc
if tool == "em++":
    emcc.run_via_emxx = True
try:
    sys.exit(emcc.run(sys.argv))
except SystemExit:
    raise
except KeyboardInterrupt:
    sys.exit(1)
