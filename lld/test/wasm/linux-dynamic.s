# RUN: rm -rf %t && split-file %s %t && cd %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-linux-musl lib.s -o lib.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-linux-musl main.s -o main.o
# RUN: wasm-ld -m wasm32linux -shared -soname lib.so.1 lib.o -o lib.so
# RUN: obj2yaml lib.so | FileCheck --check-prefix=LIB %s
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr lib.so | FileCheck --check-prefix=LIB-DIS %s
# RUN: wasm-ld -m wasm32linux -pie -dynamic-linker /lib/ld.so main.o lib.so -o main
# RUN: obj2yaml main | FileCheck --check-prefix=MAIN %s
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr main | FileCheck --check-prefix=MAIN-DIS %s
# RUN: llvm-strings main | FileCheck --check-prefix=NAMES %s

## A program needs its symbols from somewhere. A library may do without.
# RUN: not wasm-ld -m wasm32linux -pie main.o -o /dev/null 2>&1 | FileCheck --check-prefix=UNDEF %s
# UNDEF: undefined symbol: lib_fn

## Dynamic linking for Linux. The file starts with an ELF header, in a section of
## its own. Nothing but the memory, the table and their bases is imported, so
## what the loader finds out is in memory.

# LIB:       - Type:            CUSTOM
# LIB-NEXT:    Name:            linux.dynamic
# LIB-NEXT:    Payload:         7F454C46
# LIB-NOT:   - Type:            EXPORT
# LIB-NOT:     Field:           main_
# LIB-NOT:     Name:            dylink.0

# LIB-DIS-LABEL: <__wasm_start>:
# LIB-DIS:         global.get
# LIB-DIS:         memory.init 0, 0
## A cell holds the address of a symbol that another file may define.
# LIB-DIS-LABEL: <main_fn@plt>:
# LIB-DIS:         global.get
# LIB-DIS:         i32.load
# LIB-DIS:         call_indirect
# LIB-DIS-LABEL: <main_data@got>:
# LIB-DIS:         global.get
# LIB-DIS:         i32.load
# LIB-DIS-NEXT:    end

## A program names its loader first.
# MAIN:      - Type:            CUSTOM
# MAIN-NEXT:   Name:            linux.interp
# MAIN-NEXT:   Payload:         2F6C69622F6C642E736F
# MAIN-NEXT: - Type:            CUSTOM
# MAIN-NEXT:   Name:            linux.dynamic

# MAIN-DIS-LABEL: <lib_fn@plt>:
# MAIN-DIS:         call_indirect

## The program exports what the library needs, and names the library.
# NAMES-DAG: lib.so.1
# NAMES-DAG: main_fn
# NAMES-DAG: main_data

#--- lib.s
	.functype main_fn () -> ()

	.globl	lib_fn
lib_fn:
	.functype lib_fn () -> ()
	call main_fn
	global.get main_data@GOT
	drop
	end_function

	.section .custom_section.target_features,"",@
	.int8 2
	.int8 43
	.int8 7
	.ascii "atomics"
	.int8 43
	.int8 11
	.ascii "bulk-memory"

#--- main.s
	.functype lib_fn () -> ()

	.globl	_start
_start:
	.functype _start () -> ()
	call lib_fn
	end_function

	.globl	main_fn
main_fn:
	.functype main_fn () -> ()
	end_function

	.section .data.main_data,"",@
	.p2align 2
	.globl	main_data
main_data:
	.int32 42
	.size main_data, 4

	.section .custom_section.target_features,"",@
	.int8 2
	.int8 43
	.int8 7
	.ascii "atomics"
	.int8 43
	.int8 11
	.ascii "bulk-memory"
