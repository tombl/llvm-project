//===- LinuxDynamic.h -------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Dynamic linking for Linux (-m wasm32linux and wasm64linux).
//
// Linux loads code as it does on any machine: a loader in user space maps the
// files, and reads ELF's tables to connect them. So these files hold ELF's
// tables, as data. That is one thing more than an ELF file needs, as each
// thread is an instance of its own: nothing but memory is shared between
// threads, so what the loader finds out has to be in memory, and may not be in
// a global or an import.
//
//  - The file starts with a custom section, "linux.dynamic", after
//    "linux.interp" in a program. It holds an ELF header, whose offsets are
//    offsets in the wasm file. The header leads to the program headers, in the
//    data, and those to all the rest.
//  - PT_LOAD gives the place of a data segment. PT_WASM_TABLE gives the slots
//    of the function table that the file needs. The first slot holds a function
//    that fills the memory; in a program with a fixed address it then goes on
//    to the entry point.
//  - An address of a function is a slot. The value of a function symbol is
//    relative to the file's first slot, unless it is a program with a fixed
//    address.
//  - An address from another file is in a cell of the data, which the loader
//    relocates, like an entry of ELF's global offset table. The compiler reads
//    it from an imported global. The linker turns that into a call of a small
//    function, which has the same size. Likewise, a call to a function of
//    another file becomes a call to a stub that calls through a cell.
//
//===----------------------------------------------------------------------===//

#ifndef LLD_WASM_LINUX_DYNAMIC_H
#define LLD_WASM_LINUX_DYNAMIC_H

#include "lld/Common/LLVM.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/Object/Wasm.h"

namespace lld::wasm {

class DefinedFunction;
class FunctionSymbol;
class OutputSection;
class OutputSegment;
class SharedFile;
class Symbol;

// True if the output takes part in dynamic linking: a library, a program that
// is linked with -pie, or the loader itself, which is a program with a fixed
// address that has a -soname.
bool isLinuxDynamic();

// True if a symbol is found through a cell, as another file may define it.
bool isPreemptible(const Symbol *sym);

// Called for each use of an address by code, of a thread-local variable's base,
// and for each call.
void addAddressStub(Symbol *sym);
void addCallStub(FunctionSymbol *sym);

// The function to call for what the compiler reads from a global, if any.
const DefinedFunction *getAddressStub(const Symbol *sym);

// The segment and the custom section that hold the tables.
OutputSegment *createDynamicSegment();
OutputSection *createDynamicSection();
// The custom section that holds the path of a program's loader, as PT_INTERP
// gives it in ELF. The kernel runs that instead of the program.
OutputSection *createInterpSection();

// Once relocations are scanned: picks the symbols, and gives the segment its
// size.
void finalizeDynamicSegment(ArrayRef<OutputSegment *> segments);
// Once functions and memory have their places: writes the stubs.
void writeStubs();
// Once the output's layout is known: writes the tables.
void writeDynamicSegment();

// Input files.
bool isLinuxDynamicObject(const llvm::object::WasmObjectFile &obj);
void parseLinuxDynamicObject(SharedFile *file);

} // namespace lld::wasm

#endif
