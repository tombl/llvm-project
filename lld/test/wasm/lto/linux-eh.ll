; LTO generates the same exception handling for Linux as the compiler does,
; without options to repeat its choices.
; RUN: llvm-as %s -o %t.o
; RUN: wasm-ld %t.o -o %t.wasm --lto-O0 --no-entry --import-undefined --export=cleanup
; RUN: llvm-objdump -d --no-show-raw-insn %t.wasm | FileCheck %s

target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-i128:128-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-musl"

; CHECK-LABEL: <cleanup>:
; CHECK: try_table
; CHECK: call
; CHECK: call
; CHECK: throw_ref
define void @cleanup() #0 personality ptr @__gxx_wasm_personality_v0 {
  invoke void @may_throw()
          to label %done unwind label %unwind

unwind:
  %pad = cleanuppad within none []
  call void @release() [ "funclet"(token %pad) ]
  cleanupret from %pad unwind to caller

done:
  ret void
}

declare void @may_throw()
declare void @release()
declare i32 @__gxx_wasm_personality_v0(...)

attributes #0 = { "target-features"="+exception-handling,+multivalue,+reference-types" }
