//===- LinkerScript.cpp ---------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// This file implements the subset of the linker script language that a program
// with its own memory layout needs, such as an operating system kernel. The
// language is that of the ELF port, but the parser is not: most of what the ELF
// one handles (program headers, memory regions, versions, overlays) has no
// counterpart in a wasm module. Anything this file does not know is an error.
//
//===----------------------------------------------------------------------===//

#include "LinkerScript.h"
#include "Config.h"
#include "InputChunks.h"
#include "OutputSegment.h"
#include "SymbolTable.h"
#include "Symbols.h"
#include "lld/Common/CommonLinkerContext.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/SaveAndRestore.h"

using namespace llvm;
using namespace llvm::wasm;

namespace lld::wasm {

static OutputSegment *createSegment(StringRef name, bool isBss) {
  auto *segment = make<OutputSegment>(name);
  segment->isBss = isBss;
  if (ctx.arg.sharedMemory)
    segment->initFlags = WASM_DATA_SEGMENT_IS_PASSIVE;
  return segment;
}

namespace {

using Expr = std::function<uint64_t()>;

// Splits a script into tokens. The tokens differ between expressions, where
// `a-b` is three, and everything else, where it is a name.
class ScriptLexer {
protected:
  enum class State { Script, Expr };
  struct Token {
    StringRef str;
    explicit operator bool() const { return !str.empty(); }
    operator StringRef() const { return str; }
  };

  ScriptLexer(MemoryBufferRef mb)
      : filename(mb.getBufferIdentifier()), begin(mb.getBufferStart()),
        rest(mb.getBuffer()) {}

  std::string getCurrentLocation() {
    size_t line = 1 + StringRef(begin, prev.data() - begin).count('\n');
    return (filename + ":" + Twine(line)).str();
  }
  // Errors cascade, so report only the first.
  void setError(const Twine &msg) {
    if (!errorCount())
      error(getCurrentLocation() + ": " + msg);
  }
  bool atEOF() { return errorCount() || (rest = skipSpace(rest)).empty(); }
  StringRef peek() {
    if (atEOF())
      return "";
    if (rest[0] == '"')
      return rest.substr(0, rest.find('"', 1) + 1);
    if (lexState == State::Expr && rest.starts_with("<<"))
      return rest.substr(0, 2);
    StringRef tok = rest.take_while([&](char c) {
      return isAlnum(c) || StringRef("_.$").contains(c) ||
             (lexState == State::Script &&
              StringRef("/\\~=+[]*?-!^:").contains(c));
    });
    return tok.empty() ? rest.substr(0, 1) : tok;
  }
  StringRef next() {
    StringRef tok = peek();
    if (!tok.empty()) {
      prev = tok;
      rest = rest.substr(tok.size());
    }
    return tok;
  }
  bool consume(StringRef tok) {
    if (peek() != tok)
      return false;
    next();
    return true;
  }
  void expect(StringRef tok) {
    if (atEOF())
      setError("unexpected EOF");
    else if (StringRef got = next(); got != tok)
      setError(tok + " expected, but got " + got);
  }
  Token till(StringRef tok) {
    if (atEOF())
      setError("unexpected EOF");
    StringRef str = next();
    return {str == tok ? "" : str};
  }

  State lexState = State::Script;

private:
  StringRef skipSpace(StringRef s) {
    while (true) {
      s = s.ltrim();
      if (s.starts_with("/*")) {
        size_t e = s.find("*/", 2);
        if (e == StringRef::npos)
          setError("unclosed comment in a linker script");
        s = e == StringRef::npos ? "" : s.substr(e + 2);
      } else if (s.starts_with("#")) {
        s = s.drop_until([](char c) { return c == '\n'; });
      } else {
        return s;
      }
    }
  }

  StringRef filename;
  const char *begin;
  StringRef rest;
  StringRef prev = {begin, 0};
};

class ScriptParser final : ScriptLexer {
public:
  ScriptParser(LinkerScript &script, MemoryBufferRef mb)
      : ScriptLexer(mb), script(script) {}

  void readScript();

private:
  bool readAssignment(StringRef tok);
  void readOutputSection(StringRef name);
  void readInput(StringRef filePattern, StringRef section, bool keep);
  Expr readExpr();
  Expr readSum();
  Expr readPrimary();
  Expr readParenExpr();
  ScriptCommand &add(ScriptCommand::Kind kind, StringRef name);

  LinkerScript &script;
};

} // anonymous namespace

ScriptCommand &ScriptParser::add(ScriptCommand::Kind kind, StringRef name) {
  ScriptCommand &cmd = script.commands.emplace_back();
  cmd.kind = kind;
  cmd.name = name;
  cmd.location = getCurrentLocation();
  return cmd;
}

void ScriptParser::readScript() {
  while (!atEOF()) {
    StringRef tok = next();
    if (atEOF() || tok == ";")
      continue;
    if (tok != "SECTIONS") {
      if (!readAssignment(tok))
        setError("unknown directive: " + tok);
      continue;
    }
    expect("{");
    while (Token cmd = till("}"))
      if (cmd.str != ";" && !readAssignment(cmd))
        readOutputSection(cmd);
  }
}

// <symbol> = <expr> ;
bool ScriptParser::readAssignment(StringRef name) {
  if (!consume("="))
    return false;
  if (name.starts_with("\""))
    setError("quoted names are not supported: " + name);
  ScriptCommand &cmd = add(ScriptCommand::Assign, name);
  cmd.expr = readExpr();
  expect(";");
  return true;
}

// <name> : [AT(<expr>)] [ALIGN(<expr>)] { ... }
void ScriptParser::readOutputSection(StringRef name) {
  expect(":");
  if (name.starts_with("\""))
    setError("quoted names are not supported: " + name);
  if (name != "/DISCARD/" && !script.sectionAddresses.try_emplace(name).second)
    setError("output section " + name + " is described twice");

  add(ScriptCommand::BeginSection, name);
  if (consume("AT"))
    script.commands.back().expr = readParenExpr();
  if (consume("ALIGN"))
    script.commands.back().alignExpr = readParenExpr();
  expect("{");
  while (Token tok = till("}")) {
    // CONSTRUCTORS only means something for formats such as a.out.
    if (tok.str == ";" || tok.str == "CONSTRUCTORS" || readAssignment(tok))
      continue;
    if (tok.str == "KEEP") {
      expect("(");
      readInput(next(), name, /*keep=*/true);
      expect(")");
    } else {
      readInput(tok, name, /*keep=*/false);
    }
  }
  add(ScriptCommand::EndSection, name);
}

// *(<pattern>...) or *(SORT(<pattern>...))
void ScriptParser::readInput(StringRef filePattern, StringRef section,
                             bool keep) {
  if (filePattern != "*") {
    setError("expected * or KEEP, but got " + filePattern);
    return;
  }
  ScriptCommand &cmd = add(ScriptCommand::Input, section);
  cmd.keep = keep;
  expect("(");
  if (consume("SORT") || consume("SORT_BY_NAME"))
    cmd.sort = ScriptCommand::Name;
  else if (consume("SORT_BY_ALIGNMENT"))
    cmd.sort = ScriptCommand::Alignment;
  if (cmd.sort)
    expect("(");
  while (Token tok = till(")")) {
    // This also catches SORT(...) next to other patterns, and EXCLUDE_FILE.
    if (StringRef("(){};").contains(tok.str[0]) || peek() == "(") {
      setError("section pattern expected, but got " + tok.str);
      return;
    }
    cmd.patterns.addPattern(SingleStringMatcher(tok));
  }
  if (cmd.sort)
    expect(")");
}

// <sum> [<< <sum>]...
Expr ScriptParser::readExpr() {
  SaveAndRestore saved(lexState, State::Expr);
  Expr lhs = readSum();
  while (consume("<<"))
    lhs = [lhs, rhs = readSum()] { return lhs() << (rhs() % 64); };
  return lhs;
}

// <primary> [(+|-) <primary>]...
Expr ScriptParser::readSum() {
  Expr lhs = readPrimary();
  while (true) {
    if (consume("+"))
      lhs = [lhs, rhs = readPrimary()] { return lhs() + rhs(); };
    else if (consume("-"))
      lhs = [lhs, rhs = readPrimary()] { return lhs() - rhs(); };
    else
      return lhs;
  }
}

Expr ScriptParser::readParenExpr() {
  expect("(");
  Expr e = readExpr();
  expect(")");
  return e;
}

Expr ScriptParser::readPrimary() {
  if (peek() == "(")
    return readParenExpr();

  StringRef tok = next();
  std::string location = getCurrentLocation();
  if (tok == ".")
    return [&s = script] { return s.dot; };
  if (tok == "ALIGN")
    return [&s = script, e = readParenExpr(), location] {
      return s.alignDot(e(), location);
    };
  if (tok == "ADDR") {
    expect("(");
    StringRef name = next();
    expect(")");
    return [&s = script, name, location]() -> uint64_t {
      auto it = s.sectionAddresses.find(name);
      if (it != s.sectionAddresses.end())
        return it->second;
      error(location + ": undefined output section: " + name);
      return 0;
    };
  }
  if (!tok.empty() && isDigit(tok[0])) {
    uint64_t value = 0;
    if (tok.consume_front("0x") ? tok.getAsInteger(16, value)
                                : tok.getAsInteger(10, value))
      setError("malformed number: " + tok);
    return [value] { return value; };
  }
  if (tok.empty() || !(isAlpha(tok[0]) || tok[0] == '_')) {
    setError("expression expected, but got " + tok);
    return [] { return 0; };
  }
  script.referencedSymbols.emplace_back(tok, location);
  return [&s = script, tok] { return s.getSymbolValue(tok); };
}

void LinkerScript::read(MemoryBufferRef mb) {
  ScriptParser(*this, mb).readScript();
}

uint64_t LinkerScript::alignDot(uint64_t alignment,
                                const Twine &location) const {
  // ALIGN(0) means no alignment, as in the ELF port.
  if (alignment == 0)
    return dot;
  if (isPowerOf2_64(alignment))
    return alignTo(dot, alignment);
  error(location + ": alignment must be a power of 2");
  return dot;
}

uint64_t LinkerScript::getSymbolValue(StringRef name) const {
  auto it = symbolValues.find(name);
  if (it != symbolValues.end())
    return it->second;
  // declareSymbols() has checked that anything else is a data symbol.
  if (definedSymbols.contains(name))
    return 0; // Not assigned yet in the first pass.
  return cast<DefinedData>(symtab->find(name))->getVA();
}

void LinkerScript::matchInputs() {
  std::vector<ScriptCommand *> inputs;
  for (ScriptCommand &cmd : commands)
    if (cmd.kind == ScriptCommand::Input)
      inputs.push_back(&cmd);

  for (ObjFile *file : ctx.objectFiles) {
    for (InputChunk *chunk : file->segments) {
      if (chunk->discarded)
        continue;
      if (chunk->isTLS()) {
        error(toString(chunk) + ": a linker script cannot place thread-local "
                                "data");
        continue;
      }
      auto it = llvm::find_if(inputs, [&](ScriptCommand *cmd) {
        return cmd->patterns.match(chunk->name);
      });
      if (it == inputs.end())
        continue; // An error if it stays live, see createSegments().
      if ((*it)->name == "/DISCARD/") {
        chunk->discarded = true;
        chunk->live = false;
      } else {
        (*it)->chunks.push_back(chunk);
      }
    }
  }
}

void LinkerScript::declareSymbols() {
  for (const ScriptCommand &cmd : commands) {
    if (cmd.kind != ScriptCommand::Assign || cmd.name == "." ||
        definedSymbols.contains(cmd.name))
      continue;
    Symbol *sym = symtab->find(cmd.name);
    if (sym && sym->isDefined())
      error(cmd.location + ": symbol is already defined: " + cmd.name);
    else if (sym && !isa<DataSymbol>(sym) && !sym->isLazy())
      error(cmd.location + ": a linker script can only define data symbols: " +
            cmd.name);
    else
      definedSymbols[cmd.name] = symtab->addOptionalDataSymbol(cmd.name);
  }
  for (const auto &[name, location] : referencedSymbols) {
    if (definedSymbols.contains(name))
      continue;
    Symbol *sym = symtab->find(name);
    if (!isa_and_nonnull<DefinedData>(sym) || sym->isDiscarded())
      error(location + ": undefined data symbol: " + name);
  }
}

// Turns the live chunks of each input description into one output segment.
void LinkerScript::createSegments() {
  DenseSet<InputChunk *> placed;
  ScriptCommand *section = nullptr;
  for (ScriptCommand &cmd : commands) {
    if (cmd.kind == ScriptCommand::BeginSection)
      section = &cmd;
    if (cmd.kind != ScriptCommand::Input)
      continue;

    llvm::erase_if(cmd.chunks, [](InputChunk *c) { return !c->live; });
    if (cmd.chunks.empty())
      continue;
    placed.insert_range(cmd.chunks);
    if (cmd.sort == ScriptCommand::Name)
      llvm::stable_sort(cmd.chunks, [](InputChunk *a, InputChunk *b) {
        return a->name < b->name;
      });
    else if (cmd.sort == ScriptCommand::Alignment)
      llvm::stable_sort(cmd.chunks, [](InputChunk *a, InputChunk *b) {
        return a->alignment > b->alignment;
      });

    cmd.segment =
        createSegment(cmd.name, llvm::all_of(cmd.chunks, [](InputChunk *c) {
                        return c->name.starts_with(".bss");
                      }));
    for (InputChunk *chunk : cmd.chunks)
      cmd.segment->addInputSegment(chunk);
    cmd.segment->finalizeInputSegments();
    section->alignment =
        std::max(section->alignment, uint64_t(1) << cmd.segment->alignment);
  }

  for (ObjFile *file : ctx.objectFiles)
    for (InputChunk *chunk : file->segments)
      if (chunk->live && !placed.contains(chunk))
        error("no rule in the linker script places " + toString(chunk));
}

// Moves the location counter through the script. If `out` is set, addresses are
// final: check them, and collect the segments.
void LinkerScript::runCommands(uint64_t start,
                               std::vector<OutputSegment *> *out) {
  dot = start;
  bool inSection = false;
  uint64_t written = 0; // The end of what the current section has written.

  // Memory that a section skips reads as zero, but the module does not store
  // it: it is a segment that __wasm_init_memory fills.
  auto fillTo = [&](uint64_t end) {
    if (!out || end == written)
      return;
    if (!out->empty() && out->back()->isBss &&
        out->back()->startVA + out->back()->size == written) {
      out->back()->size += end - written;
      return;
    }
    OutputSegment *gap = createSegment(".bss", /*isBss=*/true);
    gap->startVA = written;
    gap->size = end - written;
    out->push_back(gap);
  };

  for (ScriptCommand &cmd : commands) {
    switch (cmd.kind) {
    case ScriptCommand::Assign: {
      uint64_t value = cmd.expr();
      if (cmd.name != ".") {
        symbolValues[cmd.name] = value;
      } else if (value >= dot) {
        dot = value;
      } else if (out) {
        error(cmd.location + ": unable to move the location counter backward");
      }
      break;
    }
    case ScriptCommand::BeginSection: {
      if (cmd.name == "/DISCARD/")
        break;
      dot = alignTo(dot, cmd.alignment);
      if (cmd.alignExpr)
        dot = alignDot(cmd.alignExpr(), cmd.location);
      sectionAddresses[cmd.name] = written = dot;
      inSection = true;
      if (out && cmd.expr && cmd.expr() != dot)
        error(cmd.location + ": the load address of " + cmd.name +
              " must be its address");
      break;
    }
    case ScriptCommand::Input: {
      if (!cmd.segment)
        break;
      std::vector<InputChunk *> &chunks = cmd.segment->inputSegments;
      dot = alignTo(dot, uint64_t(1) << chunks.front()->alignment);
      cmd.segment->startVA = dot;
      // Align each chunk's address, not its offset in the segment: only the
      // first chunk's alignment determines where the segment starts.
      for (InputChunk *chunk : chunks) {
        dot = alignTo(dot, uint64_t(1) << chunk->alignment);
        chunk->outputSegmentOffset = dot - cmd.segment->startVA;
        dot += chunk->getSize();
      }
      cmd.segment->size = dot - cmd.segment->startVA;
      fillTo(cmd.segment->startVA);
      if (out)
        out->push_back(cmd.segment);
      written = dot;
      break;
    }
    case ScriptCommand::EndSection:
      if (inSection)
        fillTo(dot);
      inSection = false;
      break;
    }
  }
}

uint64_t LinkerScript::assignAddresses(uint64_t start,
                                       std::vector<OutputSegment *> &out) {
  createSegments();

  // An expression may use a symbol or section that comes later in the script.
  // Repeat until nothing moves.
  constexpr int maxPasses = 10;
  for (int pass = 0;; ++pass) {
    StringMap<uint64_t> symbols = symbolValues, sections = sectionAddresses;
    uint64_t end = dot;
    runCommands(start, nullptr);
    if (errorCount())
      return dot;
    if (symbols == symbolValues && sections == sectionAddresses && end == dot)
      break;
    if (pass == maxPasses) {
      error("the addresses in the linker script do not converge");
      return dot;
    }
  }
  runCommands(start, &out);

  for (auto &entry : definedSymbols)
    if (entry.second)
      entry.second->setVA(symbolValues.lookup(entry.first()));
  return dot;
}

} // namespace lld::wasm
