//===- LinuxDynamic.cpp ---------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "LinuxDynamic.h"
#include "Config.h"
#include "InputChunks.h"
#include "InputElement.h"
#include "InputFiles.h"
#include "OutputSections.h"
#include "OutputSegment.h"
#include "SymbolTable.h"
#include "Symbols.h"
#include "SyntheticSections.h"
#include "WriterUtils.h"
#include "lld/Common/CommonLinkerContext.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Object/ELFTypes.h"
#include "llvm/Support/Path.h"

using namespace llvm;
using namespace llvm::ELF;
using namespace llvm::object;
using namespace llvm::support::endian;
using namespace llvm::wasm;

namespace lld::wasm {

// ELF has no number for WebAssembly. This one is in wide use for it.
static constexpr uint16_t EM_WASM = 0x4157;

static constexpr uint8_t OPCODE_CALL_INDIRECT = 0x11;
static constexpr uint8_t OPCODE_I32_LOAD = 0x28;
static constexpr uint8_t OPCODE_I64_LOAD = 0x29;
static constexpr uint8_t OPCODE_I32_WRAP_I64 = 0xa7;

// The slots of the function table that the file needs.
static constexpr uint32_t PT_WASM_TABLE = 0x6d736177;

// Relocations of a word of memory. S is the symbol's address, A the addend.
enum : uint32_t {
  R_LINUX_NONE = 0,
  R_LINUX_ADDR = 1,           // S + A, a slot if S is a function
  R_LINUX_RELATIVE = 2,       // __memory_base + A
  R_LINUX_TABLE_RELATIVE = 3, // __table_base + A
  R_LINUX_DTPMOD = 4,         // the number of the file that has S
  R_LINUX_DTPOFF = 5,         // S + A in that file's thread-local storage
  R_LINUX_TPOFF = 6,          // S + A from the thread pointer
};

namespace {

// A word of the data for the loader to fill in.
struct Cell {
  uint32_t type;
  const Symbol *sym;
  int64_t addend;
};

struct Reloc {
  uint64_t offset;
  uint32_t type;
  const Symbol *sym;
  int64_t addend;
};

enum class StubKind { Address, Call };

struct Stub {
  StubKind kind;
  DefinedFunction *func;
  // Of its first cell, if it has one.
  int cell = -1;
};

class SyntheticData : public InputChunk {
public:
  SyntheticData(StringRef name)
      : InputChunk(nullptr, InputChunk::DataSegment, name, 4) {
    live = true;
  }
  void set(ArrayRef<uint8_t> bytes) { rawData = bytes; }
};

class LinuxDynamicSection : public SyntheticSection {
public:
  LinuxDynamicSection()
      : SyntheticSection(WASM_SEC_CUSTOM, "linux.dynamic") {}
  bool isNeeded() const override { return true; }
  void writeBody() override;
};

class LinuxInterpSection : public SyntheticSection {
public:
  LinuxInterpSection() : SyntheticSection(WASM_SEC_CUSTOM, "linux.interp") {}
  bool isNeeded() const override { return true; }
  void writeBody() override { bodyOutputStream << ctx.arg.dynamicLinker; }
};

struct State {
  OutputSegment *segment = nullptr;
  SyntheticData *chunk = nullptr;
  LinuxDynamicSection *section = nullptr;
  ArrayRef<OutputSegment *> segments;
  bool hasTLS = false;

  std::vector<Cell> cells;
  DenseMap<std::pair<const Symbol *, uint32_t>, int> cellOf;
  MapVector<Symbol *, Stub> addressStubs;
  MapVector<Symbol *, Stub> callStubs;

  // Of relocations in the inputs' data.
  struct DataReloc {
    const InputChunk *chunk;
    const WasmRelocation *rel;
  };
  std::vector<DataReloc> dataRelocs;

  // Without the empty first one. Undefined symbols first.
  SmallVector<const Symbol *, 0> symbols;
  size_t numUndefined = 0;
  DenseMap<const Symbol *, uint32_t> symbolIndex;

  // Set by the first build. The second one can't change the size.
  uint64_t cellsOffset = 0;
  SmallVector<uint8_t, 0> bytes;
};

} // namespace

static State *state;

static bool is64() { return ctx.arg.is64.value_or(false); }
static uint64_t wordSize() { return is64() ? 8 : 4; }

bool isLinuxDynamic() {
  return ctx.arg.linuxOutput && (ctx.isPic || !ctx.arg.soName.empty());
}

static bool isListed(const Symbol *sym) {
  return !sym->isHidden() && !sym->isLocal() &&
         ctx.arg.dynamicList.contains(sym->getName());
}

bool isPreemptible(const Symbol *sym) {
  if (sym->isShared())
    return true;
  if (isListed(sym))
    return true;
  if (!ctx.isPic || sym->isHidden() || sym->isLocal())
    return false;
  // An executable's own symbols come first in the search.
  if (sym->isDefined() && (!ctx.arg.shared || ctx.arg.bsymbolic))
    return false;
  return true;
}

//===----------------------------------------------------------------------===//
// Stubs
//===----------------------------------------------------------------------===//

static int addCell(uint32_t type, const Symbol *sym, int64_t addend = 0) {
  auto [it, inserted] =
      state->cellOf.try_emplace({sym, type}, state->cells.size());
  if (inserted)
    state->cells.push_back({type, sym, addend});
  return it->second;
}

// The two words that __tls_get_addr takes, for a variable, or for the start of
// this file's thread-local storage. Always the first in a pair.
static int addModuleCells(const Symbol *sym) {
  int cell = addCell(R_LINUX_DTPMOD, sym);
  int offset = addCell(R_LINUX_DTPOFF, sym);
  assert(offset == cell + 1);
  (void)offset;
  return cell;
}

static const WasmSignature *addressSignature() {
  static WasmSignature sig32{{ValType::I32}, {}};
  static WasmSignature sig64{{ValType::I64}, {}};
  return is64() ? &sig64 : &sig32;
}

static const WasmSignature *tlsSignature() {
  static WasmSignature sig32{{ValType::I32}, {ValType::I32}};
  static WasmSignature sig64{{ValType::I64}, {ValType::I64}};
  return is64() ? &sig64 : &sig32;
}

static DefinedFunction *createStub(const Symbol *sym, StringRef suffix,
                                   const WasmSignature &sig) {
  // Local symbols can share a name.
  StringRef name = saver().save(sym->getName() + suffix);
  for (unsigned i = 1; symtab->find(name); ++i)
    name = saver().save(sym->getName() + suffix + "." + Twine(i));
  auto *func = make<SyntheticFunction>(sig, name);
  DefinedFunction *def =
      symtab->addSyntheticFunction(name, WASM_SYMBOL_VISIBILITY_HIDDEN, func);
  def->isUsedInRegularObj = true;
  def->markLive();
  return def;
}

// A library's thread-local storage has no fixed place, as the library may be
// loaded late. A program's has, and so do those of the libraries that it is
// linked with.
static bool usesTlsGetAddr() { return ctx.arg.shared; }

static const Symbol *getTlsGetAddr() {
  Symbol *sym = symtab->find("__tls_get_addr");
  if (!sym) {
    sym = symtab->addUndefinedFunction("__tls_get_addr", std::nullopt,
                                       std::nullopt, WASM_SYMBOL_UNDEFINED,
                                       nullptr, tlsSignature(), true);
    sym->isUsedInRegularObj = true;
  }
  sym->markLive();
  return sym;
}

void addAddressStub(Symbol *sym) {
  // Code without thread-local variables of its own reads the thread pointer.
  if (sym == ctx.sym.tlsBase && !state->hasTLS)
    return;
  if (state->addressStubs.count(sym))
    return;
  Stub stub{StubKind::Address,
            createStub(sym, sym->isTLS() || sym == ctx.sym.tlsBase ? "@tls"
                                                                   : "@got",
                       *addressSignature())};

  if (sym == ctx.sym.tlsBase || sym->isTLS()) {
    // For a variable of this file, start from this file's storage.
    const Symbol *target = sym->isTLS() && isPreemptible(sym) ? sym : nullptr;
    if (usesTlsGetAddr()) {
      stub.cell = addModuleCells(target);
      addCell(R_LINUX_ADDR, getTlsGetAddr());
    } else {
      stub.cell = addCell(R_LINUX_TPOFF, target);
      // Other imports are known by now.
      if (!ctx.sym.tlsBase->hasGlobalIndex()) {
        ctx.sym.tlsBase->isUsedInRegularObj = true;
        ctx.sym.tlsBase->markLive();
        out.importSec->addImport(ctx.sym.tlsBase);
      }
    }
  } else if (isPreemptible(sym)) {
    stub.cell = addCell(R_LINUX_ADDR, sym);
  } else if (auto *f = dyn_cast<FunctionSymbol>(sym)) {
    if (!f->isStub && f->isDefined())
      out.elemSec->addEntry(f);
  }
  state->addressStubs.insert({sym, stub});
}

const DefinedFunction *getAddressStub(const Symbol *sym) {
  if (!state)
    return nullptr;
  auto it = state->addressStubs.find(const_cast<Symbol *>(sym));
  return it == state->addressStubs.end() ? nullptr : it->second.func;
}

// Like other linkers with -Bsymbolic-non-weak-functions, and like this one for
// other systems, a library calls its own functions directly. Only weak ones,
// such as C++'s operator new, are there to be replaced. The address of any
// function is the same everywhere.
static bool callsThroughCell(const FunctionSymbol *sym) {
  if (!isPreemptible(sym))
    return false;
  return !sym->isDefined() || sym->isShared() || sym->isWeak() || isListed(sym);
}

void addCallStub(FunctionSymbol *sym) {
  if (!callsThroughCell(sym) || state->callStubs.count(sym))
    return;
  // The kernel provides functions with an import name.
  if (sym->isUndefined() && sym->importName)
    return;
  Stub stub{StubKind::Call, createStub(sym, "@plt", *sym->getSignature())};
  stub.cell = addCell(R_LINUX_ADDR, sym);
  state->callStubs.insert({sym, stub});
}

static uint64_t cellVA(int cell) {
  return state->segment->startVA + state->cellsOffset + cell * wordSize();
}

static void setBody(DefinedFunction *func, StringRef content) {
  std::string body;
  raw_string_ostream os(body);
  writeUleb128(os, content.size(), "function size");
  os << content;
  cast<SyntheticFunction>(func->function)
      ->setBody(arrayRefFromStringRef(saver().save(body)));
}

static void writeAdd(raw_ostream &os) {
  writeU8(os, is64() ? WASM_OPCODE_I64_ADD : WASM_OPCODE_I32_ADD, "add");
}

static void writeGlobalGet(raw_ostream &os, const GlobalSymbol *sym) {
  writeU8(os, WASM_OPCODE_GLOBAL_GET, "global.get");
  writeUleb128(os, sym->getGlobalIndex(), "global index");
}

static void writeAddress(raw_ostream &os, uint64_t va) {
  writePtrConst(os, va, is64(), "address");
  if (ctx.isPic) {
    writeGlobalGet(os, ctx.sym.memoryBase);
    writeAdd(os);
  }
}

static void writeLoadCell(raw_ostream &os, int cell) {
  uint64_t offset = 0;
  if (ctx.isPic) {
    writeGlobalGet(os, ctx.sym.memoryBase);
    offset = cellVA(cell);
  } else {
    writePtrConst(os, cellVA(cell), is64(), "cell");
  }
  writeU8(os, is64() ? OPCODE_I64_LOAD : OPCODE_I32_LOAD, "load");
  writeMemArg(os, is64() ? 3 : 2, offset);
}

static void writeCallCell(raw_ostream &os, int cell, const WasmSignature &sig) {
  writeLoadCell(os, cell);
  if (is64())
    writeU8(os, OPCODE_I32_WRAP_I64, "wrap");
  writeU8(os, OPCODE_CALL_INDIRECT, "call_indirect");
  writeUleb128(os, out.typeSec->registerType(sig), "type index");
  writeUleb128(os, ctx.sym.indirectFunctionTable->getTableNumber(), "table");
}

static void writeAddressStub(raw_ostream &os, const Symbol *sym,
                             const Stub &stub) {
  if (sym == ctx.sym.tlsBase || sym->isTLS()) {
    if (usesTlsGetAddr()) {
      writeAddress(os, cellVA(stub.cell));
      writeCallCell(os, state->cellOf.lookup({getTlsGetAddr(), R_LINUX_ADDR}),
                    *tlsSignature());
    } else {
      writeGlobalGet(os, ctx.sym.tlsBase);
      writeLoadCell(os, stub.cell);
      writeAdd(os);
    }
    if (sym != ctx.sym.tlsBase && !isPreemptible(sym)) {
      writePtrConst(os, cast<DefinedData>(sym)->getVA(), is64(), "offset");
      writeAdd(os);
    }
    return;
  }
  if (stub.cell >= 0)
    return writeLoadCell(os, stub.cell);
  if (auto *d = dyn_cast<DefinedData>(sym))
    return writeAddress(os, d->getVA());
  auto *f = dyn_cast<DefinedFunction>(sym);
  if (!f || f->isStub || !f->hasTableIndex()) {
    // An undefined weak symbol.
    writePtrConst(os, 0, is64(), "null");
    return;
  }
  writePtrConst(os, f->getTableIndex(), is64(), "slot");
  if (ctx.isPic) {
    writeGlobalGet(os, ctx.sym.tableBase);
    writeAdd(os);
  }
}

void writeStubs() {
  for (auto &[sym, stub] : state->addressStubs) {
    std::string content;
    raw_string_ostream os(content);
    writeUleb128(os, 0, "num locals");
    writeAddressStub(os, sym, stub);
    writeU8(os, WASM_OPCODE_END, "END");
    setBody(stub.func, content);
  }
  for (auto &[sym, stub] : state->callStubs) {
    cast<FunctionSymbol>(sym)->setFunctionIndex(stub.func->getFunctionIndex());
    const WasmSignature &sig = *sym->getSignature();
    std::string content;
    raw_string_ostream os(content);
    writeUleb128(os, 0, "num locals");
    for (size_t i = 0; i < sig.Params.size(); ++i) {
      writeU8(os, WASM_OPCODE_LOCAL_GET, "local.get");
      writeUleb128(os, i, "local index");
    }
    writeCallCell(os, stub.cell, sig);
    writeU8(os, WASM_OPCODE_END, "END");
    setBody(stub.func, content);
  }
}

//===----------------------------------------------------------------------===//
// Tables
//===----------------------------------------------------------------------===//

OutputSegment *createDynamicSegment() {
  state = make<State>();
  for (const ObjFile *file : ctx.objectFiles)
    for (const InputChunk *segment : file->segments)
      state->hasTLS |= segment->live && segment->isTLS();
  state->segment = make<OutputSegment>(".dynamic");
  state->segment->initFlags = WASM_DATA_SEGMENT_IS_PASSIVE;
  state->chunk = make<SyntheticData>(".dynamic");
  state->segment->addInputSegment(state->chunk);
  return state->segment;
}

OutputSection *createDynamicSection() {
  state->section = make<LinuxDynamicSection>();
  return state->section;
}

OutputSection *createInterpSection() { return make<LinuxInterpSection>(); }

static bool isDataAddress(const WasmRelocation &rel) {
  switch (rel.Type) {
  case R_WASM_TABLE_INDEX_I32:
  case R_WASM_TABLE_INDEX_I64:
  case R_WASM_MEMORY_ADDR_I32:
  case R_WASM_MEMORY_ADDR_I64:
    return true;
  default:
    return false;
  }
}

static uint32_t hashGnu(StringRef name) {
  uint32_t h = 5381;
  for (uint8_t c : name)
    h = h * 33 + c;
  return h;
}

static uint32_t numBuckets(size_t numHashed) {
  return std::max<size_t>(numHashed / 4, 1);
}

// The word that a relocation in the data ends up as.
static Reloc dataReloc(const State::DataReloc &r) {
  const Symbol *sym = r.chunk->file->getSymbol(*r.rel);
  // Of thread-local storage, the loader relocates the initial contents.
  uint64_t offset = r.chunk->outputSeg->startVA +
                    r.chunk->getChunkOffset(r.rel->Offset -
                                            r.chunk->getInputSectionOffset());
  if (isPreemptible(sym))
    return {offset, R_LINUX_ADDR, sym, r.rel->Addend};
  int64_t value = r.chunk->file->calcNewValue(*r.rel, 0, r.chunk);
  bool isSlot = r.rel->Type == R_WASM_TABLE_INDEX_I32 ||
                r.rel->Type == R_WASM_TABLE_INDEX_I64;
  return {offset, isSlot ? R_LINUX_TABLE_RELATIVE : R_LINUX_RELATIVE, nullptr,
          value};
}

namespace {

// Lays the tables out, after the cells. Runs twice: first for the size.
template <class ELFT> class Builder {
  LLVM_ELF_IMPORT_TYPES_ELFT(ELFT)

  SmallVector<uint8_t, 0> buf;
  uint64_t baseVA = state->segment->startVA;
  StringMap<uint32_t> strings;
  SmallVector<char, 0> strtab{'\0'};

  uint64_t va() const { return baseVA + buf.size(); }
  void align(uint64_t n) { buf.resize(alignTo(buf.size(), n)); }
  template <class T> void add(const T &v) {
    auto *p = reinterpret_cast<const uint8_t *>(&v);
    buf.append(p, p + sizeof(T));
  }
  uint32_t str(StringRef s) {
    if (s.empty())
      return 0;
    auto [it, inserted] = strings.try_emplace(s, strtab.size());
    if (inserted) {
      strtab.append(s.begin(), s.end());
      strtab.push_back('\0');
    }
    return it->second;
  }

  Elf_Sym symbol(const Symbol *sym);
  std::vector<Elf_Phdr> programHeaders(uint64_t phdrVA, uint64_t dynVA,
                                       uint64_t dynSize);
  void hashTable();

public:
  Elf_Ehdr ehdr{};
  uint64_t dynVA = 0;

  SmallVector<uint8_t, 0> run();
};

} // namespace

// Where a segment starts in the file. Zero until the layout is known.
static uint64_t fileOffset(const OutputSegment *seg) {
  for (const InputChunk *chunk : seg->inputSegments)
    if (chunk->outputSec)
      return chunk->outputSec->getDataOffset() + chunk->outSecOff -
             chunk->outputSegmentOffset;
  return 0;
}

template <class ELFT> typename ELFT::Sym Builder<ELFT>::symbol(const Symbol *sym) {
  Elf_Sym s{};
  s.st_name = str(sym->getName());
  uint8_t type = isa<FunctionSymbol>(sym) ? STT_FUNC
                 : sym->isTLS()           ? STT_TLS
                                          : STT_OBJECT;
  bool isDef = sym->isDefined() && !sym->isShared();
  s.setBindingAndType(sym->isWeak() ? STB_WEAK : STB_GLOBAL, type);
  if (!isDef)
    return s;
  // Nothing has a section. This only says that it's defined.
  s.st_shndx = SHN_ABS;
  if (auto *f = dyn_cast<DefinedFunction>(sym)) {
    s.st_value = f->getTableIndex();
    s.st_size = 1;
  } else {
    auto *d = cast<DefinedData>(sym);
    s.st_value = d->getVA();
    s.st_size = d->segment ? d->getSize() : 0;
  }
  return s;
}

template <class ELFT>
std::vector<typename ELFT::Phdr>
Builder<ELFT>::programHeaders(uint64_t phdrVA, uint64_t dynVA,
                              uint64_t dynSize) {
  uint64_t dynamicOffset = fileOffset(state->segment);
  std::vector<Elf_Phdr> phdrs;
  auto addPhdr = [&](uint32_t type, uint32_t flags, uint64_t offset,
                     uint64_t va, uint64_t fileSize, uint64_t memSize,
                     uint64_t alignment) {
    Elf_Phdr p{};
    p.p_type = type;
    p.p_flags = flags;
    p.p_offset = offset;
    p.p_vaddr = va;
    p.p_paddr = va;
    p.p_filesz = fileSize;
    p.p_memsz = memSize;
    p.p_align = alignment;
    phdrs.push_back(p);
  };
  // The size isn't known here. The caller fills it in.
  addPhdr(PT_PHDR, PF_R, dynamicOffset + phdrVA - baseVA, phdrVA, 0, 0,
          wordSize());
  for (const OutputSegment *seg : state->segments) {
    uint64_t offset = seg->isBss ? 0 : fileOffset(seg);
    uint64_t size = seg == state->segment ? state->bytes.size() : seg->size;
    uint32_t flags =
        seg->name.starts_with(".rodata") ? PF_R : uint32_t(PF_R | PF_W);
    if (size || seg == state->segment)
      addPhdr(PT_LOAD, flags, offset, seg->startVA, seg->isBss ? 0 : size,
              size, uint64_t{1} << seg->alignment);
    if (seg->isTLS())
      addPhdr(PT_TLS, PF_R, offset, seg->startVA, size, size,
              uint64_t{1} << seg->alignment);
  }
  addPhdr(PT_DYNAMIC, PF_R | PF_W, dynamicOffset + dynVA - baseVA, dynVA,
          dynSize, dynSize, wordSize());
  addPhdr(PT_WASM_TABLE, PF_R | PF_X, 0, ctx.arg.tableBase, 0,
          out.elemSec->numEntries(), 1);
  return phdrs;
}

// DT_GNU_HASH. The defined symbols are sorted by bucket.
template <class ELFT> void Builder<ELFT>::hashTable() {
  ArrayRef<const Symbol *> defined =
      ArrayRef(state->symbols).drop_front(state->numUndefined);
  constexpr unsigned wordBits = sizeof(uintX_t) * 8;
  constexpr unsigned shift = 26;
  uint32_t buckets = numBuckets(defined.size());
  uint32_t maskWords =
      NextPowerOf2(std::max<uint64_t>(defined.size() * 12 / wordBits, 1) - 1);
  uint32_t first = state->numUndefined + 1;

  std::vector<uintX_t> bloom(maskWords);
  std::vector<uint32_t> bucket(buckets), chain;
  for (auto [i, sym] : llvm::enumerate(defined)) {
    uint32_t h = hashGnu(sym->getName());
    uintX_t &word = bloom[(h / wordBits) & (maskWords - 1)];
    word |= uintX_t(1) << (h % wordBits);
    word |= uintX_t(1) << ((h >> shift) % wordBits);
    if (!bucket[h % buckets])
      bucket[h % buckets] = first + i;
    bool isLast =
        i + 1 == defined.size() ||
        hashGnu(defined[i + 1]->getName()) % buckets != h % buckets;
    chain.push_back((h & ~1u) | isLast);
  }

  for (uint32_t v : {buckets, first, maskWords, uint32_t(shift)})
    add(Elf_Word(v));
  for (uintX_t v : bloom)
    add(Elf_Off(v));
  for (uint32_t v : bucket)
    add(Elf_Word(v));
  for (uint32_t v : chain)
    add(Elf_Word(v));
}

template <class ELFT> SmallVector<uint8_t, 0> Builder<ELFT>::run() {
  // The headers come first. Their number is known, but not what they say.
  size_t numHeaders = programHeaders(0, 0, 0).size();
  uint64_t phdrVA = baseVA + sizeof(Elf_Ehdr);
  buf.resize(sizeof(Elf_Ehdr) + numHeaders * sizeof(Elf_Phdr));
  state->cellsOffset = buf.size();

  // Everything that has a relocation.
  std::vector<Reloc> relocs;
  for (auto [i, cell] : llvm::enumerate(state->cells)) {
    // A file knows the offset of its own variables.
    if (cell.type != R_LINUX_DTPOFF || cell.sym)
      relocs.push_back({cellVA(i), cell.type, cell.sym, cell.addend});
    add(uintX_t(0));
  }
  for (const State::DataReloc &r : state->dataRelocs)
    relocs.push_back(dataReloc(r));
  // The loader, which has a fixed address, has nothing to do for these.
  assert(ctx.isPic || llvm::none_of(relocs, [](const Reloc &r) {
           return r.type == R_LINUX_RELATIVE ||
                  r.type == R_LINUX_TABLE_RELATIVE;
         }));

  align(16);
  uint64_t symVA = va();
  add(Elf_Sym{});
  for (const Symbol *sym : state->symbols)
    add(symbol(sym));

  uint64_t relaVA = va();
  for (const Reloc &r : relocs) {
    Elf_Rela rela{};
    rela.r_offset = r.offset;
    rela.setSymbolAndType(r.sym ? state->symbolIndex.lookup(r.sym) : 0, r.type,
                          false);
    rela.r_addend = r.addend;
    add(rela);
  }
  uint64_t relaSize = va() - relaVA;

  align(8);
  uint64_t hashVA = va();
  hashTable();

  // The strings come last, as other tables add to them.
  std::vector<std::pair<uint64_t, uint64_t>> dyn;
  SmallSetVector<StringRef, 0> needed;
  for (const SharedFile *file : ctx.sharedFiles)
    needed.insert(file->soName);
  for (StringRef name : needed)
    dyn.push_back({DT_NEEDED, str(name)});
  if (!ctx.arg.soName.empty())
    dyn.push_back({DT_SONAME, str(ctx.arg.soName)});
  if (!ctx.arg.rpath.empty())
    dyn.push_back({DT_RUNPATH, str(saver().save(llvm::join(ctx.arg.rpath, ":")))});
  if (ctx.sym.callCtors->isLive() && ctx.sym.callCtors->hasTableIndex())
    dyn.push_back({DT_INIT, ctx.sym.callCtors->getTableIndex()});
  dyn.push_back({DT_GNU_HASH, hashVA});
  dyn.push_back({DT_SYMTAB, symVA});
  dyn.push_back({DT_SYMENT, sizeof(Elf_Sym)});
  if (relaSize) {
    dyn.push_back({DT_RELA, relaVA});
    dyn.push_back({DT_RELASZ, relaSize});
    dyn.push_back({DT_RELAENT, sizeof(Elf_Rela)});
  }
  if (!ctx.arg.shared)
    dyn.push_back({DT_DEBUG, 0});
  align(8);
  uint64_t strVA = va();
  dyn.push_back({DT_STRTAB, strVA});
  dyn.push_back({DT_STRSZ, strtab.size()});
  dyn.push_back({DT_NULL, 0});
  buf.append(strtab.begin(), strtab.end());

  align(16);
  dynVA = va();
  for (auto [tag, value] : dyn) {
    add(Elf_Off(tag));
    add(Elf_Off(value));
  }
  uint64_t dynSize = va() - dynVA;

  std::vector<Elf_Phdr> phdrs = programHeaders(phdrVA, dynVA, dynSize);
  phdrs[0].p_filesz = phdrs.size() * sizeof(Elf_Phdr);
  phdrs[0].p_memsz = phdrs.size() * sizeof(Elf_Phdr);

  memcpy(ehdr.e_ident, ElfMagic, 4);
  ehdr.e_ident[EI_CLASS] = is64() ? ELFCLASS64 : ELFCLASS32;
  ehdr.e_ident[EI_DATA] = ELFDATA2LSB;
  ehdr.e_ident[EI_VERSION] = EV_CURRENT;
  ehdr.e_type = ctx.isPic ? ET_DYN : ET_EXEC;
  ehdr.e_machine = EM_WASM;
  ehdr.e_version = EV_CURRENT;
  if (!ctx.arg.shared)
    if (auto *entry =
            dyn_cast_or_null<DefinedFunction>(symtab->find(ctx.arg.entry)))
      if (entry->hasTableIndex())
        ehdr.e_entry = entry->getTableIndex();
  ehdr.e_phoff = fileOffset(state->segment) + phdrVA - baseVA;
  ehdr.e_ehsize = sizeof(Elf_Ehdr);
  ehdr.e_phentsize = sizeof(Elf_Phdr);
  ehdr.e_phnum = phdrs.size();

  // In memory, the offset is one from the start of memory.
  Elf_Ehdr loaded = ehdr;
  loaded.e_phoff = phdrVA;
  memcpy(buf.data(), &loaded, sizeof(loaded));
  assert(phdrs.size() == numHeaders);
  memcpy(buf.data() + sizeof(loaded), phdrs.data(),
         phdrs.size() * sizeof(Elf_Phdr));
  return std::move(buf);
}

template <class ELFT> static void build() {
  Builder<ELFT> builder;
  SmallVector<uint8_t, 0> bytes = builder.run();
  assert(state->bytes.empty() || state->bytes.size() == bytes.size());
  state->bytes = std::move(bytes);
  state->chunk->set(state->bytes);
  if (state->section) {
    std::string &body = state->section->body;
    auto *p = reinterpret_cast<const char *>(&builder.ehdr);
    // After the section's name.
    if (body.size() > sizeof(builder.ehdr))
      body.replace(body.size() - sizeof(builder.ehdr), sizeof(builder.ehdr), p,
                   sizeof(builder.ehdr));
  }
  if (ctx.sym.dynamic)
    ctx.sym.dynamic->setVA(builder.dynVA);
  if (ctx.sym.ehdrStart)
    ctx.sym.ehdrStart->setVA(state->segment->startVA);
}

static void build() {
  if (is64())
    build<ELF64LE>();
  else
    build<ELF32LE>();
}

void LinuxDynamicSection::writeBody() {
  // Of the right size. writeDynamicSegment() fills it in.
  bodyOutputStream << std::string(
      is64() ? sizeof(ELF64LE::Ehdr) : sizeof(ELF32LE::Ehdr), '\0');
}

void finalizeDynamicSegment(ArrayRef<OutputSegment *> segments) {
  state->segments = segments;
  SetVector<const Symbol *> undefined, defined;

  auto use = [&](const Symbol *sym) {
    if (!sym->isDefined() || sym->isShared())
      undefined.insert(sym);
    else
      defined.insert(sym);
  };

  for (const OutputSegment *seg : segments) {
    for (const InputChunk *chunk : seg->inputSegments) {
      if (!chunk->file)
        continue;
      for (const WasmRelocation &rel : chunk->getRelocations()) {
        const Symbol *sym = chunk->file->getSymbol(rel);
        if (!isDataAddress(rel))
          continue;
        bool preemptible = isPreemptible(sym);
        if (preemptible)
          use(sym);
        else if (!ctx.isPic || !sym->isLive() || !sym->isDefined())
          continue;
        state->dataRelocs.push_back({chunk, &rel});
      }
    }
  }
  for (const Cell &cell : state->cells)
    if (cell.sym)
      use(cell.sym);
  for (Symbol *sym : symtab->symbols())
    if (sym->isExported() && sym->isLive() && !sym->isShared() &&
        (isa<DefinedFunction>(sym) || isa<DefinedData>(sym)))
      defined.insert(sym);

  // Others need the slots of these.
  for (const Symbol *sym : defined)
    if (auto *f = dyn_cast<DefinedFunction>(sym))
      out.elemSec->addEntry(const_cast<DefinedFunction *>(f));
  if (!ctx.arg.shared)
    if (auto *entry =
            dyn_cast_or_null<DefinedFunction>(symtab->find(ctx.arg.entry)))
      out.elemSec->addEntry(entry);
  if (ctx.sym.callCtors->isLive())
    out.elemSec->addEntry(ctx.sym.callCtors);

  SmallVector<const Symbol *, 0> sorted = defined.takeVector();
  uint32_t buckets = numBuckets(sorted.size());
  llvm::stable_sort(sorted, [&](const Symbol *a, const Symbol *b) {
    return hashGnu(a->getName()) % buckets < hashGnu(b->getName()) % buckets;
  });
  state->symbols = undefined.takeVector();
  state->numUndefined = state->symbols.size();
  llvm::append_range(state->symbols, sorted);
  for (auto [i, sym] : llvm::enumerate(state->symbols))
    state->symbolIndex[sym] = i + 1;

  build();
  state->segment->size = state->bytes.size();
}

void writeDynamicSegment() { build(); }

//===----------------------------------------------------------------------===//
// Input files
//===----------------------------------------------------------------------===//

static const WasmSection *findDynamicSection(const WasmObjectFile &obj) {
  for (const SectionRef &ref : obj.sections()) {
    const WasmSection &sec = obj.getWasmSection(ref);
    if (sec.Type != WASM_SEC_CUSTOM)
      break;
    if (sec.Name == "linux.dynamic")
      return &sec;
  }
  return nullptr;
}

bool isLinuxDynamicObject(const WasmObjectFile &obj) {
  return findDynamicSection(obj);
}

template <class ELFT> static void parse(SharedFile *file) {
  LLVM_ELF_IMPORT_TYPES_ELFT(ELFT)
  const WasmObjectFile &obj = *file->getWasmObj();
  StringRef data = obj.getData();
  auto bad = [&] { fatal(toString(file) + ": corrupt linux.dynamic section"); };

  ArrayRef<uint8_t> header = findDynamicSection(obj)->Content;
  if (header.size() < sizeof(Elf_Ehdr))
    bad();
  Elf_Ehdr ehdr;
  memcpy(&ehdr, header.data(), sizeof(ehdr));
  if (memcmp(ehdr.e_ident, ElfMagic, 4) ||
      ehdr.e_ident[EI_CLASS] != (ELFT::Is64Bits ? ELFCLASS64 : ELFCLASS32) ||
      ehdr.e_phentsize != sizeof(Elf_Phdr) ||
      ehdr.e_phoff + uint64_t(ehdr.e_phnum) * sizeof(Elf_Phdr) > data.size())
    bad();
  std::vector<Elf_Phdr> phdrs(ehdr.e_phnum);
  memcpy(phdrs.data(), data.data() + ehdr.e_phoff,
         phdrs.size() * sizeof(Elf_Phdr));

  // Reads n values of type T at an address.
  auto read = [&](uint64_t va, size_t n, auto &to) {
    using T = typename std::decay_t<decltype(to)>::value_type;
    for (const Elf_Phdr &p : phdrs) {
      if (p.p_type != PT_LOAD || va < p.p_vaddr ||
          va - p.p_vaddr > p.p_filesz ||
          n > (p.p_filesz - (va - p.p_vaddr)) / sizeof(T))
        continue;
      uint64_t offset = p.p_offset + (va - p.p_vaddr);
      if (offset + n * sizeof(T) > data.size())
        bad();
      to.resize(n);
      memcpy(to.data(), data.data() + offset, n * sizeof(T));
      return;
    }
    bad();
  };

  std::vector<Elf_Dyn> dyn;
  uint64_t firstSlot = 0;
  for (const Elf_Phdr &p : phdrs) {
    if (p.p_type == PT_DYNAMIC)
      read(p.p_vaddr, p.p_filesz / sizeof(Elf_Dyn), dyn);
    else if (p.p_type == PT_WASM_TABLE)
      firstSlot = p.p_vaddr;
  }
  auto get = [&](int64_t tag) -> uint64_t {
    for (const Elf_Dyn &d : dyn)
      if (d.getTag() == tag)
        return d.getVal();
    return 0;
  };

  std::vector<char> strtab;
  read(get(DT_STRTAB), get(DT_STRSZ), strtab);
  if (strtab.empty() || strtab.back())
    bad();
  auto str = [&](uint64_t offset) -> StringRef {
    if (offset >= strtab.size())
      bad();
    return saver().save(StringRef(strtab.data() + offset));
  };
  if (uint64_t name = get(DT_SONAME))
    file->soName = str(name);

  // The hash table has only the defined symbols, and tells their number.
  std::vector<Elf_Word> head;
  uint64_t hashVA = get(DT_GNU_HASH);
  read(hashVA, 4, head);
  uint32_t numBuckets = head[0], first = head[1], maskWords = head[2];
  uint64_t bucketVA =
      hashVA + 4 * sizeof(Elf_Word) + uint64_t(maskWords) * sizeof(uintX_t);
  std::vector<Elf_Word> buckets, word;
  read(bucketVA, numBuckets, buckets);
  uint32_t last = 0;
  for (uint32_t b : buckets)
    last = std::max(last, b);
  if (last >= first) {
    do
      read(bucketVA +
               (uint64_t(numBuckets) + last++ - first) * sizeof(Elf_Word),
           1, word);
    while (!(word[0] & 1));
  } else {
    last = first;
  }

  std::vector<Elf_Sym> syms;
  read(get(DT_SYMTAB), last, syms);

  if (obj.elements().size() != 1)
    bad();
  ArrayRef<uint32_t> slots = obj.elements()[0].Functions;
  for (const Elf_Sym &sym : ArrayRef(syms).take_front(first).drop_front())
    (sym.getBinding() == STB_WEAK ? file->definedNames : file->undefinedNames)
        .push_back(str(sym.st_name));
  for (const Elf_Sym &sym : ArrayRef(syms).drop_front(first)) {
    StringRef name = str(sym.st_name);
    file->definedNames.push_back(name);
    uint32_t flags = sym.getBinding() == STB_WEAK ? WASM_SYMBOL_BINDING_WEAK : 0;
    Symbol *s;
    if (sym.getType() == STT_FUNC) {
      uint64_t index = sym.st_value - firstSlot;
      uint32_t imported = obj.getNumImportedFunctions();
      if (index >= slots.size() || slots[index] < imported)
        bad();
      const WasmFunction &f = obj.functions()[slots[index] - imported];
      s = symtab->addSharedFunction(name, flags, file,
                                    &obj.types()[f.SigIndex]);
    } else {
      if (sym.getType() == STT_TLS)
        flags |= WASM_SYMBOL_TLS;
      s = symtab->addSharedData(name, flags, file);
    }
    file->addSymbol(s);
  }
}

void parseLinuxDynamicObject(SharedFile *file) {
  if (is64())
    parse<ELF64LE>(file);
  else
    parse<ELF32LE>(file);
}

} // namespace lld::wasm
