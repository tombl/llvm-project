# RUN: rm -rf %t && split-file %s %t && cd %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-linux-musl lib.s -o lib.o
# RUN: wasm-ld -m wasm32linux --export-dynamic -soname lib.so -e start lib.o -o lib.so
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr lib.so | FileCheck --check-prefix=DIRECT %s
# RUN: wasm-ld -m wasm32linux --export-dynamic -soname lib.so --dynamic-list=list -e start lib.o -o lib.so
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr lib.so | FileCheck %s
# RUN: not wasm-ld -m wasm32linux --dynamic-list=bad -e start lib.o -o /dev/null 2>&1 | FileCheck --check-prefix=BAD %s

## A listed function is called through its cell, so that a program can replace
## it. Others are called directly.

# DIRECT-NOT: @plt

# CHECK-LABEL: <malloc@plt>:
# CHECK:         call_indirect
# CHECK-NOT:   <other@plt>

# BAD: error: bad: expected { symbol; ... };

#--- list
{
malloc;

unknown;
};

#--- bad
malloc;

#--- lib.s
	.globl	malloc
malloc:
	.functype malloc () -> ()
	end_function

	.globl	other
other:
	.functype other () -> ()
	end_function

	.globl	start
start:
	.functype start () -> ()
	call malloc
	call other
	end_function

	.section .custom_section.target_features,"",@
	.int8 3
	.int8 43
	.int8 15
	.ascii "mutable-globals"
	.int8 43
	.int8 7
	.ascii "atomics"
	.int8 43
	.int8 11
	.ascii "bulk-memory"
