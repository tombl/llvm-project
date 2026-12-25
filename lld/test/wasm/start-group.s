## Archives that refer to each other link in any order, so the GNU options for
## that are accepted and change nothing.

# RUN: rm -rf %t && split-file %s %t && cd %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown start.s -o start.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown a.s -o a.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown b.s -o b.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown c.s -o c.o
# RUN: llvm-ar rcs liba.a a.o c.o
# RUN: llvm-ar rcs libb.a b.o

# RUN: mkdir plain long short
# RUN: wasm-ld start.o liba.a libb.a -o plain/out.wasm
# RUN: wasm-ld start.o --start-group liba.a libb.a --end-group -o long/out.wasm
# RUN: wasm-ld start.o '-(' liba.a libb.a '-)' -o short/out.wasm
# RUN: cmp plain/out.wasm long/out.wasm
# RUN: cmp plain/out.wasm short/out.wasm
# RUN: llvm-nm plain/out.wasm | FileCheck %s

# CHECK-DAG: t a
# CHECK-DAG: t b
# CHECK-DAG: t c

#--- start.s
.functype a () -> ()
.globl _start
_start:
  .functype _start () -> ()
  call a
  end_function

#--- a.s
.functype b () -> ()
.globl a
a:
  .functype a () -> ()
  call b
  end_function

#--- b.s
.functype c () -> ()
.globl b
b:
  .functype b () -> ()
  call c
  end_function

#--- c.s
.globl c
c:
  .functype c () -> ()
  end_function
