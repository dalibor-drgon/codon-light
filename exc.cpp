// Copyright (C) 2022-2026 Exaloop Inc. <https://exaloop.io>
// Cross-platform exception handling for codon-light.
// No LLVM or libbacktrace dependencies.
// Backtrace: cpptrace on OS platforms, _Unwind_Backtrace on baremetal.
// Unwinding: system/LLVM libunwind everywhere.

#include "lib.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>

// ---------------------------------------------------------------------------
// Platform detection
// ---------------------------------------------------------------------------
#if defined(__wasm__) || defined(__wasm32__) || defined(__wasm64__)
  #define SEQ_PLATFORM_WASM
#elif !defined(__linux__) && !defined(_WIN32) && !defined(__APPLE__)
  #define SEQ_PLATFORM_BAREMETAL
#endif

// ---------------------------------------------------------------------------
// Backtrace backend selection
// ---------------------------------------------------------------------------
#if defined(SEQ_PLATFORM_BAREMETAL) || defined(SEQ_PLATFORM_WASM)
  #define SEQ_BACKTRACE_UNWIND   // _Unwind_Backtrace (libunwind or emscripten)
  #if defined(SEQ_PLATFORM_BAREMETAL)
    #include "exc_symmap.h"      // embedded symbol map support
  #endif
#else
  #define SEQ_BACKTRACE_CPPTRACE
  #include <cpptrace/cpptrace.hpp>
#endif

// ---------------------------------------------------------------------------
// Inline DWARF EH pointer-encoding constants (replaces llvm/BinaryFormat/Dwarf.h)
// Reference: DWARF v5 spec, Section 7.9 + GNU .eh_frame extensions
// ---------------------------------------------------------------------------
namespace dwarf {
enum : uint8_t {
  DW_EH_PE_omit    = 0xFF,

  // Value format (low nibble)
  DW_EH_PE_absptr  = 0x00,
  DW_EH_PE_uleb128 = 0x01,
  DW_EH_PE_udata2  = 0x02,
  DW_EH_PE_udata4  = 0x03,
  DW_EH_PE_udata8  = 0x04,
  DW_EH_PE_sleb128 = 0x09,
  DW_EH_PE_sdata2  = 0x0A,
  DW_EH_PE_sdata4  = 0x0B,
  DW_EH_PE_sdata8  = 0x0C,

  // Relative offset (bits 4-6)
  DW_EH_PE_pcrel   = 0x10,
  DW_EH_PE_textrel = 0x20,
  DW_EH_PE_datarel = 0x30,
  DW_EH_PE_funcrel = 0x40,
  DW_EH_PE_aligned = 0x50,

  // Indirection flag (bit 7)
  DW_EH_PE_indirect = 0x80,
};
} // namespace dwarf

// ---------------------------------------------------------------------------
// New flag for embedded symbol map (extends SEQ_FLAG_* in lib.h)
// ---------------------------------------------------------------------------
#ifndef SEQ_FLAG_EMBEDDED_SYMBOLS
#define SEQ_FLAG_EMBEDDED_SYMBOLS (1 << 3)
#endif

// ---------------------------------------------------------------------------
// BacktraceFrame / Backtrace
// ---------------------------------------------------------------------------
struct BacktraceFrame {
  char *function;
  char *filename;
  uintptr_t pc;
  int32_t lineno;
};

struct Backtrace {
  static const size_t LIMIT = 20;
  BacktraceFrame *frames;
  size_t count;

  void push_back(const char *function, const char *filename, uintptr_t pc,
                 int32_t lineno) {
    if (count >= LIMIT || !function || !filename)
      return;
    if (count == 0)
      frames = (BacktraceFrame *)seq_alloc(LIMIT * sizeof(*frames));

    size_t functionLen = strlen(function) + 1;
    auto *functionDup = (char *)seq_alloc_atomic(functionLen);
    memcpy(functionDup, function, functionLen);

    size_t filenameLen = strlen(filename) + 1;
    auto *filenameDup = (char *)seq_alloc_atomic(filenameLen);
    memcpy(filenameDup, filename, filenameLen);

    frames[count++] = {functionDup, filenameDup, pc, lineno};
  }

  void push_back(uintptr_t pc) { push_back("<invalid>", "<invalid>", pc, 0); }

  void free() {
    for (size_t i = 0; i < count; i++) {
      seq_free(frames[i].function);
      seq_free(frames[i].filename);
    }
    seq_free(frames);
    frames = nullptr;
    count = 0;
  }
};

// ---------------------------------------------------------------------------
// Backtrace capture
// ---------------------------------------------------------------------------

#if defined(SEQ_BACKTRACE_CPPTRACE)
// OS platforms: full symbolication via cpptrace
static void capture_backtrace(Backtrace *bt) {
  auto trace = cpptrace::generate_trace(/*skip=*/2);
  for (const auto &f : trace.frames) {
    const char *sym  = f.symbol.empty()   ? "<unknown>" : f.symbol.c_str();
    const char *file = f.filename.empty() ? "<unknown>" : f.filename.c_str();
    int32_t line = f.line.has_value() ? static_cast<int32_t>(f.line.value()) : 0;
    bt->push_back(sym, file, f.raw_address, line);
    if (bt->count >= Backtrace::LIMIT)
      break;
  }
}

#elif defined(SEQ_BACKTRACE_UNWIND)
// Baremetal / wasm: use _Unwind_Backtrace.
// Baremetal: from LLVM libunwind (ARM-A/M EHABI, RISC-V, x86_64).
// Wasm: from emscripten's -fexceptions runtime.
static _Unwind_Reason_Code unwind_bt_callback(struct _Unwind_Context *ctx,
                                               void *data) {
  auto *bt = (Backtrace *)data;
  uintptr_t pc = _Unwind_GetIP(ctx);
  if (pc == 0)
    return _URC_END_OF_STACK;
  bt->push_back(pc);
  return (bt->count < Backtrace::LIMIT) ? _URC_NO_REASON : _URC_END_OF_STACK;
}

static void capture_backtrace(Backtrace *bt) {
  _Unwind_Backtrace(unwind_bt_callback, bt);
}

#if defined(SEQ_PLATFORM_BAREMETAL)
// Resolve raw PCs to symbols using the embedded symbol map (if available).
static void resolve_backtrace_symbols(Backtrace *bt) {
  for (size_t i = 0; i < bt->count; i++) {
    const char *func = nullptr;
    const char *file = nullptr;
    int line = 0;
    if (symmap_lookup(bt->frames[i].pc, &func, &file, &line)) {
      // Replace the "<invalid>" placeholders with resolved names
      seq_free(bt->frames[i].function);
      seq_free(bt->frames[i].filename);

      size_t flen = strlen(func) + 1;
      bt->frames[i].function = (char *)seq_alloc_atomic(flen);
      memcpy(bt->frames[i].function, func, flen);

      size_t nlen = strlen(file) + 1;
      bt->frames[i].filename = (char *)seq_alloc_atomic(nlen);
      memcpy(bt->frames[i].filename, file, nlen);

      bt->frames[i].lineno = (int32_t)line;
    }
  }
}
#endif // SEQ_PLATFORM_BAREMETAL
#endif // SEQ_BACKTRACE_UNWIND

// ---------------------------------------------------------------------------
// Structs matching Codon's runtime layout
// ---------------------------------------------------------------------------

struct TypeInfo {
  seq_int_t id;
  seq_int_t *parent_ids;
  seq_int_t n_parent_ids;
  seq_str_t raw_name;
};

struct RTTIObject {
  void *data;
  TypeInfo *type;
};

struct CodonBaseExceptionType {
  int type;
};

struct CodonBaseException {
  void *obj;
  Backtrace bt;
  _Unwind_Exception unwindException;
};

struct CodonExceptionHeader {
  seq_str_t msg;
  seq_str_t func;
  seq_str_t file;
  seq_int_t line;
  seq_int_t col;
  void *python_type;
  void *cause;
};

// ---------------------------------------------------------------------------
// ULEB128 / SLEB128 readers
// ---------------------------------------------------------------------------

namespace {
template <typename Type_> static uintptr_t ReadType(const uint8_t *&p) {
  Type_ value;
  memcpy(&value, p, sizeof(Type_));
  p += sizeof(Type_);
  return static_cast<uintptr_t>(value);
}
} // namespace

static uintptr_t readULEB128(const uint8_t **data) {
  uintptr_t result = 0;
  uintptr_t shift = 0;
  unsigned char byte;
  const uint8_t *p = *data;
  do {
    byte = *p++;
    result |= (byte & 0x7f) << shift;
    shift += 7;
  } while (byte & 0x80);
  *data = p;
  return result;
}

static uintptr_t readSLEB128(const uint8_t **data) {
  uintptr_t result = 0;
  uintptr_t shift = 0;
  unsigned char byte;
  const uint8_t *p = *data;
  do {
    byte = *p++;
    result |= (byte & 0x7f) << shift;
    shift += 7;
  } while (byte & 0x80);
  *data = p;
  if ((byte & 0x40) && (shift < (sizeof(result) << 3)))
    result |= (~0 << shift);
  return result;
}

// ---------------------------------------------------------------------------
// Encoded pointer support (DWARF EH)
// ---------------------------------------------------------------------------

static unsigned getEncodingSize(uint8_t encoding) {
  if (encoding == dwarf::DW_EH_PE_omit)
    return 0;
  switch (encoding & 0x0F) {
  case dwarf::DW_EH_PE_absptr:  return sizeof(uintptr_t);
  case dwarf::DW_EH_PE_udata2:  return sizeof(uint16_t);
  case dwarf::DW_EH_PE_udata4:  return sizeof(uint32_t);
  case dwarf::DW_EH_PE_udata8:  return sizeof(uint64_t);
  case dwarf::DW_EH_PE_sdata2:  return sizeof(int16_t);
  case dwarf::DW_EH_PE_sdata4:  return sizeof(int32_t);
  case dwarf::DW_EH_PE_sdata8:  return sizeof(int64_t);
  default: abort();
  }
}

static uintptr_t readEncodedPointer(const uint8_t **data, uint8_t encoding) {
  uintptr_t result = 0;
  const uint8_t *p = *data;

  if (encoding == dwarf::DW_EH_PE_omit)
    return result;

  // Value format
  switch (encoding & 0x0F) {
  case dwarf::DW_EH_PE_absptr:  result = ReadType<uintptr_t>(p); break;
  case dwarf::DW_EH_PE_uleb128: result = readULEB128(&p);        break;
  case dwarf::DW_EH_PE_sleb128: result = readSLEB128(&p);        break;
  case dwarf::DW_EH_PE_udata2:  result = ReadType<uint16_t>(p);  break;
  case dwarf::DW_EH_PE_udata4:  result = ReadType<uint32_t>(p);  break;
  case dwarf::DW_EH_PE_udata8:  result = ReadType<uint64_t>(p);  break;
  case dwarf::DW_EH_PE_sdata2:  result = ReadType<int16_t>(p);   break;
  case dwarf::DW_EH_PE_sdata4:  result = ReadType<int32_t>(p);   break;
  case dwarf::DW_EH_PE_sdata8:  result = ReadType<int64_t>(p);   break;
  default: abort();
  }

  // Relative offset
  switch (encoding & 0x70) {
  case dwarf::DW_EH_PE_absptr:  break;
  case dwarf::DW_EH_PE_pcrel:   result += (uintptr_t)(*data); break;
  case dwarf::DW_EH_PE_textrel:
  case dwarf::DW_EH_PE_datarel:
  case dwarf::DW_EH_PE_funcrel:
  case dwarf::DW_EH_PE_aligned:
  default: abort();
  }

  // Indirection
  if (encoding & dwarf::DW_EH_PE_indirect)
    result = *((uintptr_t *)result);

  *data = p;
  return result;
}

// ---------------------------------------------------------------------------
// RTTI type checking
// ---------------------------------------------------------------------------

static bool isinstance(void *obj, seq_int_t type) {
  auto *info = ((RTTIObject *)obj)->type;
  if (info->id == type)
    return true;
  if (info->parent_ids) {
    auto *p = info->parent_ids;
    while (*p) {
      if (*p++ == type)
        return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
// Exception cleanup
// ---------------------------------------------------------------------------

static void seq_delete_exc(_Unwind_Exception *expToDelete) {
  if (!expToDelete || expToDelete->exception_class != SEQ_EXCEPTION_CLASS)
    return;
  auto *exc = (CodonBaseException *)((char *)expToDelete + seq_exc_offset());
  if (seq_flags & SEQ_FLAG_DEBUG)
    exc->bt.free();
  seq_free(exc);
}

static void seq_delete_unwind_exc(_Unwind_Reason_Code reason,
                                  _Unwind_Exception *expToDelete) {
  seq_delete_exc(expToDelete);
}

// ---------------------------------------------------------------------------
// seq_exc_init — no-op without JIT
// ---------------------------------------------------------------------------

void seq_exc_init(int flags) {
  (void)flags;
}

// ---------------------------------------------------------------------------
// seq_alloc_exc — allocate exception, capture backtrace
// ---------------------------------------------------------------------------

SEQ_FUNC void *seq_alloc_exc(void *obj) {
  const size_t size = sizeof(CodonBaseException);
  auto *e = (CodonBaseException *)memset(seq_alloc(size), 0, size);
  assert(e);
  e->obj = obj;
  e->unwindException.exception_class = SEQ_EXCEPTION_CLASS;
  e->unwindException.exception_cleanup = seq_delete_unwind_exc;

  if (seq_flags & SEQ_FLAG_DEBUG) {
    e->bt.frames = nullptr;
    e->bt.count = 0;
    capture_backtrace(&e->bt);

#if defined(SEQ_PLATFORM_BAREMETAL)
    // On baremetal, optionally resolve symbols from the embedded map
    if (seq_flags & SEQ_FLAG_EMBEDDED_SYMBOLS)
      resolve_backtrace_symbols(&e->bt);
#endif
  }

  return &(e->unwindException);
}

// ---------------------------------------------------------------------------
// Output formatting helpers
// ---------------------------------------------------------------------------

static void print_from_last_dot(seq_str_t s, std::ostringstream &buf) {
  char *p = s.str;
  int64_t n = s.len;
  for (int64_t i = n - 1; i >= 0; i--) {
    if (p[i] == '.') {
      p += (i + 1);
      n -= (i + 1);
      break;
    }
  }
  buf.write(p, (size_t)n);
}

std::string codon::runtime::makeBacktraceFrameString(uintptr_t pc,
                                                     const std::string &func,
                                                     const std::string &file, int line,
                                                     int col) {
  std::ostringstream buf;
  buf << "[\033[33m0x" << std::hex << pc << std::dec << "\033[0m]";
  if (!func.empty()) {
    buf << " \033[32m" << func << "\033[0m";
    if (!file.empty()) {
      buf << " at \033[36m" << file << "\033[0m";
      if (line != 0) {
        buf << ":\033[33m" << line << "\033[0m";
        if (col != 0)
          buf << ":\033[33m" << col << "\033[0m";
      }
    }
  }
  return buf.str();
}

// ---------------------------------------------------------------------------
// seq_terminate — format and print exception, then abort
// ---------------------------------------------------------------------------

SEQ_FUNC void seq_terminate(void *exc) {
  auto *base = (CodonBaseException *)((char *)exc + seq_exc_offset());
  void *obj = base->obj;
  auto *hdr = *(CodonExceptionHeader **)obj;
  auto tname = ((RTTIObject *)obj)->type->raw_name;

  if (std::string(tname.str, tname.len) == "SystemExit") {
    seq_int_t status = *(seq_int_t *)(hdr + 1);
    exit((int)status);
  }

  std::ostringstream buf;
  if (seq_flags & SEQ_FLAG_CAPTURE_OUTPUT)
    buf << codon::runtime::getCapturedOutput();

  buf << "\033[1m";
  print_from_last_dot(tname, buf);
  if (hdr->msg.len > 0) {
    buf << ": \033[0m";
    buf.write(hdr->msg.str, hdr->msg.len);
  } else {
    buf << "\033[0m";
  }

  buf << "\n\n\033[1mRaised from:\033[0m \033[32m";
  buf.write(hdr->func.str, hdr->func.len);
  buf << "\033[0m\n";
  buf.write(hdr->file.str, hdr->file.len);
  if (hdr->line > 0) {
    buf << ":" << hdr->line;
    if (hdr->col > 0)
      buf << ":" << hdr->col;
  }
  buf << "\n";

  if (seq_flags & SEQ_FLAG_DEBUG) {
    auto *bt = &base->bt;
    if (bt->count > 0) {
      buf << "\n\033[1mBacktrace:\033[0m\n";
      for (unsigned i = 0; i < bt->count; i++) {
        auto *frame = &bt->frames[i];
        buf << "  "
            << codon::runtime::makeBacktraceFrameString(
                   frame->pc, std::string(frame->function),
                   std::string(frame->filename), frame->lineno)
            << "\n";
      }
    }
  }

  auto output = buf.str();
  fwrite(output.data(), 1, output.size(), stderr);
  abort();
}

// ---------------------------------------------------------------------------
// seq_throw
// ---------------------------------------------------------------------------

SEQ_FUNC void seq_throw(void *exc) {
  _Unwind_Reason_Code code = _Unwind_RaiseException((_Unwind_Exception *)exc);
  (void)code;
  seq_terminate(exc);
}

// ---------------------------------------------------------------------------
// LSDA / personality function
// ---------------------------------------------------------------------------

static bool handleActionValue(int64_t *resultAction, uint8_t TTypeEncoding,
                              const uint8_t *ClassInfo, uintptr_t actionEntry,
                              uint64_t exceptionClass,
                              _Unwind_Exception *exceptionObject) {
  bool ret = false;
  if (!resultAction || !exceptionObject || (exceptionClass != SEQ_EXCEPTION_CLASS))
    return ret;

  auto *excp =
      (CodonBaseException *)(((char *)exceptionObject) + seq_exc_offset());
  const uint8_t *actionPos = (uint8_t *)actionEntry, *tempActionPos;
  int64_t typeOffset = 0, actionOffset;

  for (int i = 0;; i++) {
    typeOffset = (int64_t)readSLEB128(&actionPos);
    tempActionPos = actionPos;
    actionOffset = (int64_t)readSLEB128(&tempActionPos);

    assert(typeOffset >= 0);

    if (typeOffset > 0) {
      unsigned EncSize = getEncodingSize(TTypeEncoding);
      const uint8_t *EntryP = ClassInfo - typeOffset * EncSize;
      uintptr_t P = readEncodedPointer(&EntryP, TTypeEncoding);
      auto *ThisClassInfo = reinterpret_cast<CodonBaseExceptionType *>(P);
      auto ThisClassType = ThisClassInfo->type;
      if (ThisClassType == 0 || isinstance(excp->obj, ThisClassType)) {
        *resultAction = ThisClassType;
        ret = true;
        break;
      }
    }

    if (!actionOffset)
      break;
    actionPos += actionOffset;
  }

  return ret;
}

static _Unwind_Reason_Code handleLsda(int version, const uint8_t *lsda,
                                      _Unwind_Action actions, uint64_t exceptionClass,
                                      _Unwind_Exception *exceptionObject,
                                      _Unwind_Context *context) {
  _Unwind_Reason_Code ret = _URC_CONTINUE_UNWIND;
  if (!lsda)
    return ret;

  uintptr_t pc = _Unwind_GetIP(context) - 1;
  uintptr_t funcStart = _Unwind_GetRegionStart(context);
  uintptr_t pcOffset = pc - funcStart;
  const uint8_t *ClassInfo = nullptr;

  uint8_t lpStartEncoding = *lsda++;
  if (lpStartEncoding != dwarf::DW_EH_PE_omit)
    readEncodedPointer(&lsda, lpStartEncoding);

  uint8_t ttypeEncoding = *lsda++;
  uintptr_t classInfoOffset;
  if (ttypeEncoding != dwarf::DW_EH_PE_omit) {
    classInfoOffset = readULEB128(&lsda);
    ClassInfo = lsda + classInfoOffset;
  }

  uint8_t callSiteEncoding = *lsda++;
  auto callSiteTableLength = (uint32_t)readULEB128(&lsda);
  const uint8_t *callSiteTableStart = lsda;
  const uint8_t *callSiteTableEnd = callSiteTableStart + callSiteTableLength;
  const uint8_t *actionTableStart = callSiteTableEnd;
  const uint8_t *callSitePtr = callSiteTableStart;

  while (callSitePtr < callSiteTableEnd) {
    uintptr_t start = readEncodedPointer(&callSitePtr, callSiteEncoding);
    uintptr_t length = readEncodedPointer(&callSitePtr, callSiteEncoding);
    uintptr_t landingPad = readEncodedPointer(&callSitePtr, callSiteEncoding);
    uintptr_t actionEntry = readULEB128(&callSitePtr);

    if (exceptionClass != SEQ_EXCEPTION_CLASS)
      actionEntry = 0;

    if (landingPad == 0)
      continue;

    if (actionEntry)
      actionEntry += (uintptr_t)actionTableStart - 1;

    bool exceptionMatched = false;

    if ((start <= pcOffset) && (pcOffset < (start + length))) {
      int64_t actionValue = 0;

      if (actionEntry) {
        exceptionMatched =
            handleActionValue(&actionValue, ttypeEncoding, ClassInfo, actionEntry,
                              exceptionClass, exceptionObject);
      }

      if (!(actions & _UA_SEARCH_PHASE)) {
        _Unwind_SetGR(context, __builtin_eh_return_data_regno(0),
                      (uintptr_t)exceptionObject);

        if (!actionEntry || !exceptionMatched) {
          _Unwind_SetGR(context, __builtin_eh_return_data_regno(1), 0);
        } else {
          _Unwind_SetGR(context, __builtin_eh_return_data_regno(1),
                        (uintptr_t)actionValue);
        }

        _Unwind_SetIP(context, funcStart + landingPad);
        ret = _URC_INSTALL_CONTEXT;
      } else if (exceptionMatched) {
        ret = _URC_HANDLER_FOUND;
      }

      break;
    }
  }

  return ret;
}

SEQ_FUNC _Unwind_Reason_Code seq_personality(int version, _Unwind_Action actions,
                                             uint64_t exceptionClass,
                                             _Unwind_Exception *exceptionObject,
                                             _Unwind_Context *context) {
  const auto *lsda = (uint8_t *)_Unwind_GetLanguageSpecificData(context);
  return handleLsda(version, lsda, actions, exceptionClass, exceptionObject, context);
}

// ---------------------------------------------------------------------------
// seq_exc_offset
// ---------------------------------------------------------------------------

SEQ_FUNC int64_t seq_exc_offset() {
  static CodonBaseException dummy = {};
  return (int64_t)((uintptr_t)&dummy - (uintptr_t)&(dummy.unwindException));
}

// // ---------------------------------------------------------------------------
// // OpenMP GC callback stub (called from seq_init in lib.cpp)
// // ---------------------------------------------------------------------------

// SEQ_FUNC void __kmpc_set_gc_callbacks(void *get_stack_base, void *register_thread,
//                                       void *add_roots, void *del_roots) {
//   (void)get_stack_base;
//   (void)register_thread;
//   (void)add_roots;
//   (void)del_roots;
// }
