# KEEP holds on to data that nothing refers to, and /DISCARD/ also drops what
# only the discarded data refers to.

# RUN: rm -rf %t && split-file %s %t && cd %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown a.s -o a.o
# RUN: wasm-ld -T a.lds a.o -o a.wasm
# RUN: obj2yaml a.wasm | FileCheck %s

# CHECK:       - Type:            CODE
# CHECK:         - Index:           0
# CHECK-NOT:     - Index:           1
# CHECK:       - Type:            DATA
# CHECK:           Content:         '11111111'
# CHECK-NOT:       Content:
# CHECK:       - Type:            CUSTOM

## Without gc, discarded data is still discarded.
# RUN: wasm-ld --no-gc-sections -T a.lds a.o -o nogc.wasm
# RUN: obj2yaml nogc.wasm | FileCheck %s --check-prefix=NOGC
# NOGC:            Content:         '11111111'
# NOGC:            Content:         '22222222'
# NOGC-NOT:        Content:
# NOGC:        - Type:            CUSTOM

## A symbol that only the script refers to stays, even from an archive.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown b.s -o b.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown c.s -o c.o
# RUN: rm -f c.a && llvm-ar rcs c.a c.o
# RUN: wasm-ld -T b.lds b.o c.a -o b.wasm
# RUN: obj2yaml b.wasm | FileCheck %s --check-prefix=ALIAS
# ALIAS:           Value:           65536
# ALIAS-NEXT:      Content:         '33333333'
# ALIAS:           I32_CONST
# ALIAS-NEXT:      Value:           65540
# ALIAS-NEXT:      Content:         '00000100'

#--- a.lds
SECTIONS {
  .kept : { KEEP(*(kept)) }
  .rest : { *(unused) }
  /DISCARD/ : { *(.exitcall) }
}

#--- b.lds
alias = target;
SECTIONS { . = ALIGN(65536); .data : { *(.data.target) KEEP(*(refs)) } }

#--- a.s
  .globl _start
_start:
  .functype _start () -> ()
  end_function

  .section .text.exit_fn,"",@
exit_fn:
  .functype exit_fn () -> ()
  end_function

  .section kept,"",@
kept:
  .int32 0x11111111
  .size kept, 4

  .section unused,"",@
unused:
  .int32 0x22222222
  .size unused, 4

  .section .exitcall,"",@
  .no_dead_strip exitcall
exitcall:
  .int32 exit_fn
  .size exitcall, 4

#--- b.s
  .globl _start
_start:
  .functype _start () -> ()
  end_function

  .section refs,"",@
refs:
  .int32 alias
  .size refs, 4

#--- c.s
  .section .data.target,"",@
  .globl target
target:
  .int32 0x33333333
  .size target, 4
