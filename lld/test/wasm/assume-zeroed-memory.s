# RUN: split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -o %t/main.o %t/main.s
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -o %t/features.o %t/features.s
# RUN: wasm-ld --no-gc-sections --import-memory --shared-memory \
# RUN:   -o %t/fill.wasm %t/main.o %t/features.o
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr %t/fill.wasm \
# RUN:   | FileCheck %s --check-prefixes=CHECK,FILL
# RUN: wasm-ld --no-gc-sections --import-memory --shared-memory \
# RUN:   --assume-zeroed-memory -o %t/zeroed.wasm %t/main.o %t/features.o
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr %t/zeroed.wasm \
# RUN:   | FileCheck %s --check-prefix=CHECK
# RUN: obj2yaml %t/zeroed.wasm | FileCheck %s --check-prefix=YAML

# The last of --assume-zeroed-memory and --no-assume-zeroed-memory wins.
# RUN: wasm-ld --no-gc-sections --import-memory --shared-memory \
# RUN:   --assume-zeroed-memory --no-assume-zeroed-memory \
# RUN:   -o %t/fill2.wasm %t/main.o %t/features.o
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr %t/fill2.wasm \
# RUN:   | FileCheck %s --check-prefixes=CHECK,FILL

# With only bss, a zeroed memory needs no initialization at all.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -o %t/bss.o %t/bss.s
# RUN: wasm-ld --no-gc-sections --import-memory --shared-memory \
# RUN:   --assume-zeroed-memory -o %t/bss.wasm %t/bss.o %t/features.o
# RUN: obj2yaml %t/bss.wasm | FileCheck %s --check-prefix=BSS-ONLY

# Without bulk memory, bss in an imported memory needs a data segment of zeros,
# unless the memory is known to be zero.
# RUN: wasm-ld --no-gc-sections --import-memory -o %t/mvp.wasm %t/main.o
# RUN: obj2yaml %t/mvp.wasm | FileCheck %s --check-prefix=MVP
# RUN: wasm-ld --no-gc-sections --import-memory --assume-zeroed-memory \
# RUN:   -o %t/mvp-zeroed.wasm %t/main.o
# RUN: obj2yaml %t/mvp-zeroed.wasm | FileCheck %s --check-prefix=MVP-ZEROED

# A dynamic loader puts a module's data in memory that is already in use.
# RUN: not wasm-ld --experimental-pic -shared --shared-memory \
# RUN:   --assume-zeroed-memory -o /dev/null %t/main.o %t/features.o 2>&1 \
# RUN:   | FileCheck %s --check-prefix=PIC
# RUN: not wasm-ld --experimental-pic -pie --import-memory --shared-memory \
# RUN:   --assume-zeroed-memory -o /dev/null %t/main.o %t/features.o 2>&1 \
# RUN:   | FileCheck %s --check-prefix=PIC

# The once-flag still follows the bss, which keeps its place in memory.

# CHECK:      <__wasm_init_memory>:
# CHECK:                 i32.const       69636
# CHECK-NEXT:            i32.const       0
# CHECK-NEXT:            i32.const       1
# CHECK-NEXT:            i32.atomic.rmw.cmpxchg  0
# CHECK:                 i32.const       65536
# CHECK-NEXT:            i32.const       0
# CHECK-NEXT:            i32.const       4
# CHECK-NEXT:            memory.init     0, 0
# FILL-NEXT:             i32.const       65540
# FILL-NEXT:             i32.const       0
# FILL-NEXT:             i32.const       4096
# FILL-NEXT:             memory.fill     0
# CHECK-NEXT:            i32.const       69636
# CHECK-NEXT:            i32.const       2
# CHECK-NEXT:            i32.atomic.store        0
# CHECK:                 data.drop       0
# CHECK-NEXT:            end

# Only the initialized data is in the binary.

#      YAML:  - Type:            DATA{{$}}
# YAML-NEXT:    Segments:
# YAML-NEXT:      - SectionOffset:   3
# YAML-NEXT:        InitFlags:       1
# YAML-NEXT:        Content:         2A000000
# YAML-NEXT:  - Type:            CUSTOM

#      MVP:   - Type:            DATA
# MVP-NEXT:     Segments:
# MVP-NEXT:       - SectionOffset:   8
# MVP-NEXT:         InitFlags:       0
# MVP-NEXT:         Offset:
# MVP-NEXT:           Opcode:          I32_CONST
# MVP-NEXT:           Value:           65536
# MVP-NEXT:         Content:         2A000000
# MVP-NEXT:       - SectionOffset:   20
# MVP-NEXT:         InitFlags:       0
# MVP-NEXT:         Offset:
# MVP-NEXT:           Opcode:          I32_CONST
# MVP-NEXT:           Value:           65540
# MVP-NEXT:         Content:         '00000000

#      MVP-ZEROED:   - Type:            DATA
# MVP-ZEROED-NEXT:     Segments:
# MVP-ZEROED-NEXT:       - SectionOffset:   8
# MVP-ZEROED-NEXT:         InitFlags:       0
# MVP-ZEROED-NEXT:         Offset:
# MVP-ZEROED-NEXT:           Opcode:          I32_CONST
# MVP-ZEROED-NEXT:           Value:           65536
# MVP-ZEROED-NEXT:         Content:         2A000000
# MVP-ZEROED-NEXT:   - Type:            CUSTOM

# PIC: -shared/-pie is incompatible with --assume-zeroed-memory

# BSS-ONLY-NOT: Type:            START
# BSS-ONLY-NOT: Type:            DATA
# BSS-ONLY-NOT: __wasm_init_memory

#--- main.s
.globl _start
_start:
  .functype _start () -> ()
  end_function

.section  .bss.foo,"",@
.globl  foo
.p2align  2
foo:
  .skip 4096
  .size foo, 4096

.section  .data.bar,"",@
.globl  bar
.p2align  2
bar:
  .int32  42
  .size bar, 4

#--- features.s
.section  .custom_section.target_features,"",@
  .int8 2
  .int8 43
  .int8 7
  .ascii  "atomics"
  .int8 43
  .int8 11
  .ascii  "bulk-memory"

#--- bss.s
.globl _start
_start:
  .functype _start () -> ()
  end_function

.section  .bss.foo,"",@
.globl  foo
.p2align  2
foo:
  .skip 4096
  .size foo, 4096
