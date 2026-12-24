# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-linux-musl %s -o %t.o
# RUN: wasm-ld -m wasm32linux %t.o -o %t
# RUN: obj2yaml %t | FileCheck %s
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr %t | FileCheck --check-prefix=DIS %s
# RUN: wasm-ld -m wasm32linux -s %t.o -o %t.stripped
# RUN: wasm-ld -m wasm32linux -s --export-dynamic %t.o -o %t.export
# RUN: cmp %t.stripped %t.export
# RUN: not wasm-ld -m wasm32linux --export-table %t.o -o /dev/null 2>&1 | FileCheck --check-prefix=ERR %s

## Linux provides the memory and the function table, and starts a program at the
## first slot after SIG_DFL, SIG_IGN and SIG_HOLD. That function fills the memory
## and calls the entry point. The file has no start function and no exports.
## So --export-dynamic changes nothing, as for a static ELF program.

# ERR: error: output for Linux can't export its memory or table

	.globl	_start
_start:
	.functype _start () -> ()
	i32.const val
	i32.load 0
	drop
	end_function

	.section .data.val,"",@
	.p2align 2
	.globl	val
val:
	.int32 42
	.size val, 4

	.section .tdata.tls,"T",@
	.p2align 2
	.globl	tls
tls:
	.int32 7
	.size tls, 4

	.section .custom_section.target_features,"",@
	.int8 2
	.int8 43
	.int8 7
	.ascii "atomics"
	.int8 43
	.int8 11
	.ascii "bulk-memory"

# CHECK-NOT:   - Type:            EXPORT
# CHECK-NOT:   - Type:            START
# CHECK:       - Type:            IMPORT
# CHECK:           Field:           memory
# CHECK:           Field:           __indirect_function_table
# CHECK-NOT:   - Type:            EXPORT
# CHECK-NOT:   - Type:            START
# CHECK:       - Type:            ELEM
# CHECK:             Opcode:          I32_CONST
# CHECK-NEXT:        Value:           3
# CHECK-NEXT:      Functions:       [ 0 ]

# DIS-LABEL: <__wasm_start>:
# DIS:         memory.init 0, 0
# DIS:         call 1
# DIS-NEXT:    end
