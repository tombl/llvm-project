//===- LinkerScript.h -------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLD_WASM_LINKER_SCRIPT_H
#define LLD_WASM_LINKER_SCRIPT_H

#include "lld/Common/LLVM.h"
#include "lld/Common/Strings.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/MemoryBufferRef.h"
#include <functional>
#include <string>
#include <vector>

namespace lld::wasm {

class DefinedData;
class InputChunk;
class OutputSegment;

// The script is kept as a flat list of commands. An output section is
// everything between its BeginSection and its EndSection.
struct ScriptCommand {
  enum Kind { Assign, Input, BeginSection, EndSection };
  enum SortKind { None, Name, Alignment };

  Kind kind;
  // Where the command is in the script, for error messages.
  std::string location;
  // Assign: the symbol, or "." for the location counter.
  // Others: the output section.
  StringRef name;
  // Assign: the value. BeginSection: the load address, if AT() gives one.
  std::function<uint64_t()> expr;

  // BeginSection: ALIGN(), if given, and the largest alignment of its input.
  std::function<uint64_t()> alignExpr;
  uint64_t alignment = 1;

  // Input: which data segments this takes, and those it took.
  StringMatcher patterns;
  SortKind sort = None;
  bool keep = false;
  std::vector<InputChunk *> chunks;
  OutputSegment *segment = nullptr;
};

// Lays out linear memory as a linker script says. See the "Linker Scripts"
// section of docs/WebAssembly.rst for the supported subset of the language.
class LinkerScript {
public:
  void read(MemoryBufferRef mb);

  // Hands each data segment to the first pattern that matches it, and drops
  // those that /DISCARD/ takes.
  void matchInputs();
  // Defines the symbols that the script assigns and the program refers to.
  void declareSymbols();
  // Places everything from address `start` on, and returns the end address.
  uint64_t assignAddresses(uint64_t start, std::vector<OutputSegment *> &out);

  uint64_t alignDot(uint64_t alignment, const Twine &location) const;
  uint64_t getSymbolValue(StringRef name) const;

  std::vector<ScriptCommand> commands;
  // Symbols that expressions refer to, with the location of the reference.
  std::vector<std::pair<StringRef, std::string>> referencedSymbols;
  llvm::StringMap<uint64_t> sectionAddresses;
  uint64_t dot = 0;

private:
  void createSegments();
  void runCommands(uint64_t start, std::vector<OutputSegment *> *out);

  llvm::StringMap<uint64_t> symbolValues;
  llvm::StringMap<DefinedData *> definedSymbols;
};

} // namespace lld::wasm

#endif
