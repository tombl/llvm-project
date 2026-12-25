## Autoconf looks for functions with declarations that are deliberately wrong.
## As in a static program, that is a warning, and only such a call traps.

# RUN: rm -rf %t && split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-linux-musl -o %t/lib.o %t/lib.s
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-linux-musl -o %t/right.o %t/right.s
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-linux-musl -o %t/wrong.o %t/wrong.s
# RUN: wasm-ld -m wasm32linux -shared -soname lib.so -o %t/lib.so %t/lib.o

# RUN: wasm-ld -m wasm32linux -pie -o %t/1 %t/right.o %t/wrong.o %t/lib.so 2>&1 | FileCheck --check-prefix=WARN %s
# RUN: wasm-ld -m wasm32linux -pie -o %t/2 %t/lib.so %t/wrong.o %t/right.o 2>&1 | FileCheck --check-prefix=WARN %s
# RUN: wasm-ld -m wasm32linux -pie -o %t/3 %t/wrong.o %t/lib.so %t/right.o 2>&1 | FileCheck --check-prefix=WARN %s
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr %t/1 > %t/1.txt
# RUN: FileCheck --check-prefix=RIGHT %s < %t/1.txt
# RUN: FileCheck --check-prefix=WRONG %s < %t/1.txt
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr %t/2 > %t/2.txt
# RUN: FileCheck --check-prefix=RIGHT %s < %t/2.txt
# RUN: FileCheck --check-prefix=WRONG %s < %t/2.txt
# RUN: llvm-objdump -d --no-show-raw-insn --no-leading-addr %t/3 > %t/3.txt
# RUN: FileCheck --check-prefix=RIGHT %s < %t/3.txt
# RUN: FileCheck --check-prefix=WRONG %s < %t/3.txt

# WARN: warning: function signature mismatch: foo
# WARN-NOT: error:

## The stub is function 0, and the call to the library is function 2.
# RIGHT:       <signature_mismatch:foo>:
# RIGHT:         unreachable
# RIGHT:       <__wasm_start>:
# RIGHT:       <foo@plt>:
# RIGHT:       <right>:
# RIGHT:         call 2
# WRONG:       <wrong>:
# WRONG:         call 0

#--- lib.s
.globl foo
foo:
  .functype foo (i32) -> (i32)
  local.get 0
  end_function

.section .custom_section.target_features,"",@
  .int8 2
  .int8 43
  .int8 7
  .ascii "atomics"
  .int8 43
  .int8 11
  .ascii "bulk-memory"

#--- right.s
.functype foo (i32) -> (i32)
.functype right () -> ()
.globl _start
_start:
  .functype _start () -> ()
  .functype wrong () -> ()
  call right
  call wrong
  end_function
.globl right
right:
  .functype right () -> ()
  i32.const 1
  call foo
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

#--- wrong.s
.functype foo () -> ()
.globl wrong
wrong:
  .functype wrong () -> ()
  call foo
  end_function

.section .custom_section.target_features,"",@
  .int8 2
  .int8 43
  .int8 7
  .ascii "atomics"
  .int8 43
  .int8 11
  .ascii "bulk-memory"
