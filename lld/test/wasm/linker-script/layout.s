# Lays out memory with a script, and checks the address and bytes of everything
# in it. The addresses are worked out by hand from a.lds, not from the output.

# RUN: rm -rf %t && split-file %s %t && cd %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown a.s -o a.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown b.s -o b.o
# RUN: wasm-ld --no-entry --no-gc-sections -T a.lds a.o b.o -o a.wasm
# RUN: obj2yaml a.wasm | FileCheck %s

# CHECK:       - Type:            DATA
# CHECK-NEXT:    Segments:
## .rodata, at 1 << 17.
# CHECK:             Value:           131072
# CHECK-NEXT:      Content:         A1A2
## SORT takes t.1 of b.o before t.2 of a.o. The address is aligned to 4.
# CHECK:             Value:           131076
# CHECK-NEXT:      Content:         '0100000002000000'
## SORT_BY_ALIGNMENT takes h.big of b.o before h.small of a.o. The section is
## aligned to 16.
# CHECK:             Value:           131088
# CHECK-NEXT:      Content:         BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB55
## 131088 + 17, aligned to 16, plus the 4096 bytes that the script skips. Those
## are not in the file.
# CHECK:             Value:           135216
# CHECK-NEXT:      Content:         DDDDDDDD
## Sections follow each other in the order of the script, not of the input.
# CHECK:             Value:           135220
# CHECK-NEXT:      Content:         '77'
# CHECK:             Value:           135221
# CHECK-NEXT:      Content:         '88'
## tstart, tend, hole, hole_end, alias (= aliased), bstart, bend and
## first_use (= end - 8).
# CHECK:             Value:           135224
# CHECK-NEXT:      Content:         040002000C00020030000200301002003010020058100200641002005C100200
## .bss is not in the file, and /DISCARD/ dropped `unwanted`.
# CHECK-NOT:       Content:
# CHECK:       - Type:            CUSTOM

## An imported shared memory starts with unknown contents, and is initialized
## once. .bss and skipped memory are filled with zeros, and come last because
## they have no segment index.
# RUN: wasm-ld --no-entry --no-gc-sections --shared-memory --import-memory --max-memory=1048576 --features=atomics,bulk-memory -T a.lds a.o b.o -o shared.wasm
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr shared.wasm | FileCheck %s --check-prefix=INIT
# RUN: obj2yaml shared.wasm | FileCheck %s --check-prefix=PASSIVE

# PASSIVE:       - Type:            DATACOUNT
# PASSIVE-NEXT:    Count:           7
# PASSIVE:       - Type:            DATA
# PASSIVE-COUNT-7: InitFlags:       1
# PASSIVE-NOT:     InitFlags:

# INIT-LABEL: <__wasm_init_memory>:
# INIT:         i32.const 131072
# INIT-NEXT:    i32.const 0
# INIT-NEXT:    i32.const 2
# INIT-NEXT:    memory.init 0, 0
# INIT:         i32.const 135224
# INIT-NEXT:    i32.const 0
# INIT-NEXT:    i32.const 32
# INIT-NEXT:    memory.init 6, 0
## The skipped bytes: 131105 up to 135216.
# INIT-NEXT:    i32.const 131105
# INIT-NEXT:    i32.const 0
# INIT-NEXT:    i32.const 4111
# INIT-NEXT:    memory.fill 0
## The 2 bytes before refs.
# INIT-NEXT:    i32.const 135222
# INIT-NEXT:    i32.const 0
# INIT-NEXT:    i32.const 2
# INIT-NEXT:    memory.fill 0
# INIT-NEXT:    i32.const 135256
# INIT-NEXT:    i32.const 0
# INIT-NEXT:    i32.const 12
# INIT-NEXT:    memory.fill 0
# INIT-NOT:     memory.fill
# INIT:         end

## The stack and __heap_base come after what the script places, and the script
## can start wherever --global-base or the stack leaves off.
# RUN: wasm-ld --no-entry --no-gc-sections --global-base=4096 --no-stack-first -T dot.lds a.o -o base.wasm
# RUN: obj2yaml base.wasm | FileCheck %s --check-prefix=BASE
# BASE:            Value:           4096
# BASE-NEXT:       Content:         A1A2

#--- a.lds
/* An alias can come before the symbol it names is placed. */
alias = aliased;
/* So can a use of a symbol that the script defines later. */
first_use = end - 8;
SECTIONS
{
  # This is a comment too.
  . = ALIGN((1 << 17));
  .rodata : AT(ADDR(.rodata) - 0) { *(.rodata .rodata.*) }
  . = ALIGN(4);
  .table : { tstart = .; KEEP(*(SORT(t.*))) tend = .; CONSTRUCTORS }
  .data : ALIGN(8) {
    *(SORT_BY_ALIGNMENT(h.*))
    . = ALIGN(16);
    hole = .;
    . = hole + 0x1000;
    hole_end = .;
    *(.data)
    *(x)
    *(y)
    . = ALIGN(8);
    *(refs)
  }
  .bss : { bstart = .; *(.bss .bss.*) bend = .; }
  end = .;
  /DISCARD/ : { *(unwanted) }
}

#--- dot.lds
hole = 0; hole_end = 0; tstart = 0; tend = 0; alias = 0; bstart = 0; bend = 0;
first_use = 0;
SECTIONS { all : { *(.rodata.*) *(*) } }

#--- a.s
  .section .rodata.a,"",@
ra:
  .int8 0xa1
  .int8 0xa2
  .size ra, 2

  .section t.2,"",@
t2:
  .int32 2
  .size t2, 4

  .section h.small,"",@
hsmall:
  .int8 0x55
  .size hsmall, 1

  .section y,"",@
y:
  .int8 0x88
  .size y, 1

  .section .data,"",@
aliased:
  .globl aliased
  .int32 0xdddddddd
  .size aliased, 4

  .section unwanted,"",@
unwanted:
  .int32 0x99999999
  .size unwanted, 4

  .section refs,"",@
refs:
  .int32 tstart
  .int32 tend
  .int32 hole
  .int32 hole_end
  .int32 alias
  .int32 bstart
  .int32 bend
  .int32 first_use
  .size refs, 32

#--- b.s
  .section t.1,"",@
t1:
  .int32 1
  .size t1, 4

  .section h.big,"",@
  .p2align 4
hbig:
  .int64 0xbbbbbbbbbbbbbbbb
  .int64 0xbbbbbbbbbbbbbbbb
  .size hbig, 16

  .section x,"",@
x:
  .int8 0x77
  .size x, 1

  .section .bss.z,"",@
  .p2align 2
z:
  .skip 12
  .size z, 12
