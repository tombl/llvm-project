# Whatever wasm-ld does not support or cannot honor is an error.

# RUN: rm -rf %t && split-file %s %t && cd %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown a.s -o a.o

## Data that no rule places.
# RUN: echo 'SECTIONS { .data : { *(.data) } }' > 1.lds
# RUN: not wasm-ld -T 1.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=ORPHAN
# ORPHAN: error: no rule in the linker script places a.o:(other)
# ORPHAN-NOT: no rule in the linker script

## Live code or data that refers to discarded data.
# RUN: echo 'SECTIONS { .data : { *(.data) } /DISCARD/ : { *(other) } }' > 2.lds
# RUN: not wasm-ld -T 2.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=DISCARD
# DISCARD: error: a.o:(.data): refers to `other`, which the linker script discards

# RUN: echo 'SECTIONS { . = 0x20000; . = 0x10000; .d : { *(*) } }' > 3.lds
# RUN: not wasm-ld -T 3.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=BACK
# BACK: error: 3.lds:1: unable to move the location counter backward

# RUN: echo 'SECTIONS { .d : AT(ADDR(.d) + 16) { *(*) } }' > 4.lds
# RUN: not wasm-ld -T 4.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=LMA
# LMA: error: 4.lds:1: the load address of .d must be its address

# RUN: echo 'SECTIONS { . = ALIGN(24); .d : { *(*) } }' > 5.lds
# RUN: not wasm-ld -T 5.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=ALIGN
# ALIGN: error: 5.lds:1: alignment must be a power of 2

# RUN: echo 'x = nowhere; SECTIONS { .d : { *(*) } }' > 6.lds
# RUN: not wasm-ld -T 6.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=UNDEF
# UNDEF: error: 6.lds:1: undefined data symbol: nowhere

# RUN: echo 'data = 1; SECTIONS { .d : { *(*) } }' > 7.lds
# RUN: not wasm-ld -T 7.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=DUP
# DUP: error: 7.lds:1: symbol is already defined: data

# RUN: echo 'fn = 1; SECTIONS { .d : { *(*) } }' > 8.lds
# RUN: not wasm-ld -T 8.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=FUNC
# FUNC: error: 8.lds:1: a linker script can only define data symbols: fn

# RUN: echo 'x = ADDR(.nope); SECTIONS { .d : { *(*) } }' > 9.lds
# RUN: not wasm-ld -T 9.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=ADDR
# ADDR: error: 9.lds:1: undefined output section: .nope

# RUN: echo 'SECTIONS { .d : { *(.data) } .d : { *(*) } }' > 10.lds
# RUN: not wasm-ld -T 10.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=TWICE
# TWICE: error: 10.lds:1: output section .d is described twice

# RUN: echo 'a = b + 8; b = a + 8; SECTIONS { .d : { *(*) } }' > 11.lds
# RUN: not wasm-ld -T 11.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=LOOP
# LOOP: error: the addresses in the linker script do not converge

# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown tls.s -o tls.o
# RUN: echo 'SECTIONS { .d : { *(*) } }' > 12.lds
# RUN: not wasm-ld -T 12.lds a.o tls.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=TLS
# TLS: error: tls.o:(.tdata.x): a linker script cannot place thread-local data

## Modes with no fixed layout.
# RUN: not wasm-ld -r -T 12.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=RELOC
# RELOC: error: -r and --script may not be used together
# RUN: not wasm-ld -shared --experimental-pic -T 12.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=PIC
# PIC: error: --script may not be used with -shared/-pie
# RUN: not wasm-ld -T missing.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=MISSING
# MISSING: error: cannot open missing.lds:

## Syntax.
# RUN: echo 'ENTRY(_start)' > s1.lds
# RUN: not wasm-ld -T s1.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S1
# S1: error: s1.lds:1: unknown directive: ENTRY
# RUN: echo 'SECTIONS { PROVIDE(x = .); }' > s2.lds
# RUN: not wasm-ld -T s2.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S2
# S2: error: s2.lds:1: : expected, but got (
# RUN: echo 'SECTIONS { .d : { BYTE(1) } }' > s3.lds
# RUN: not wasm-ld -T s3.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S3
# S3: error: s3.lds:1: expected * or KEEP, but got BYTE
# RUN: echo 'SECTIONS { .d : { a.o(.data) } }' > s4.lds
# RUN: not wasm-ld -T s4.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S4
# S4: error: s4.lds:1: expected * or KEEP, but got a.o
# RUN: echo 'SECTIONS { .d : { *(EXCLUDE_FILE(a.o) .data) } }' > s5.lds
# RUN: not wasm-ld -T s5.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S5
# S5: error: s5.lds:1: section pattern expected, but got EXCLUDE_FILE
# RUN: echo 'SECTIONS { .d : { *(.data SORT(.b)) } }' > s6.lds
# RUN: not wasm-ld -T s6.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S6
# S6: error: s6.lds:1: section pattern expected, but got SORT
# RUN: echo 'x = 1 * 2;' > s7.lds
# RUN: not wasm-ld -T s7.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S7
# S7: error: s7.lds:1: ; expected, but got *
# RUN: echo 'x = SIZEOF(.d);' > s8.lds
# RUN: not wasm-ld -T s8.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S8
# S8: error: s8.lds:1: ; expected, but got (
# RUN: echo 'x = 12z;' > s9.lds
# RUN: not wasm-ld -T s9.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S9
# S9: error: s9.lds:1: malformed number: 12z
# RUN: echo 'x += 1;' > s10.lds
# RUN: not wasm-ld -T s10.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S10
# S10: error: s10.lds:1: unknown directive: x
# RUN: echo 'SECTIONS { .d (NOLOAD) : { *(*) } }' > s11.lds
# RUN: not wasm-ld -T s11.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S11
# S11: error: s11.lds:1: : expected, but got (
# RUN: echo 'SECTIONS { .d : { *(*) } > ram }' > s12.lds
# RUN: not wasm-ld -T s12.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S12
# S12: error: s12.lds:1: : expected, but got ram
# RUN: echo 'SECTIONS { .d : { *(*) }' > s13.lds
# RUN: not wasm-ld -T s13.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S13
# S13: error: s13.lds:1: unexpected EOF
# RUN: echo '"x" = 1;' > s14.lds
# RUN: not wasm-ld -T s14.lds a.o -o /dev/null 2>&1 | FileCheck %s --check-prefix=S14
# S14: error: s14.lds:1: quoted names are not supported: "x"

#--- a.s
  .functype fn () -> ()

  .globl _start
_start:
  .functype _start () -> ()
  i32.const data
  drop
  call fn
  end_function

  .section .text.fn,"",@
  .weak fn2
fn2:
  .functype fn2 () -> ()
  end_function

  .section .data,"",@
  .globl data
data:
  .int32 other
  .size data, 4

  .section other,"",@
other:
  .int32 1
  .size other, 4

#--- tls.s
  .section .tdata.x,"T",@
  .no_dead_strip x
x:
  .int32 1
  .size x, 4
