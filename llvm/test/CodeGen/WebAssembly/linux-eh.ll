; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-unknown-linux-musl -mattr=+exception-handling | FileCheck %s --check-prefixes=CHECK,EXNREF
; RUN: llc < %s -asm-verbose=false -mtriple=wasm64-unknown-linux-musl -mattr=+exception-handling | FileCheck %s --check-prefixes=CHECK,EXNREF
; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-unknown-linux-musl -mattr=+exception-handling -wasm-use-legacy-eh | FileCheck %s --check-prefixes=CHECK,LEGACY
; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-unknown-linux-musl -mattr=+exception-handling -wasm-enable-eh=false -wasm-enable-sjlj=false | FileCheck %s --check-prefix=NONE
; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-linux-muslwali -mattr=+exception-handling | FileCheck %s --check-prefix=NONE
; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-unknown-wasip1 -mattr=+exception-handling | FileCheck %s --check-prefix=NONE
; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-unknown-unknown -mattr=+exception-handling | FileCheck %s --check-prefix=NONE

; Linux uses Wasm EH, in the standardized encoding, without being asked to.

%struct.__jmp_buf_tag = type { [6 x i32], i32, [32 x i32] }

; void catches() {
;   try {
;     may_throw();
;   } catch (...) {
;   }
; }

; CHECK-LABEL: catches:
; EXNREF: try_table (catch __cpp_exception
; LEGACY: try
; LEGACY: catch __cpp_exception
; NONE-LABEL: catches:
; NONE-NOT: {{try_table|end_try|throw_ref}}
; NONE: end_function
define void @catches() personality ptr @__gxx_wasm_personality_v0 {
entry:
  invoke void @may_throw()
          to label %done unwind label %dispatch

dispatch:
  %switch = catchswitch within none [label %catch] unwind to caller

catch:
  %pad = catchpad within %switch [ptr null]
  %exn = call ptr @llvm.wasm.get.exception(token %pad)
  %selector = call i32 @llvm.wasm.get.ehselector(token %pad)
  %caught = call ptr @__cxa_begin_catch(ptr %exn) [ "funclet"(token %pad) ]
  call void @__cxa_end_catch() [ "funclet"(token %pad) ]
  catchret from %pad to label %done

done:
  ret void
}

; CHECK-LABEL: jumps:
; CHECK: call __wasm_setjmp
; EXNREF: try_table (catch __c_longjmp
; LEGACY: try
; LEGACY: catch __c_longjmp
; NONE-LABEL: jumps:
; NONE-NOT: {{try_table|end_try|throw_ref}}
; NONE: call setjmp
; NONE-NOT: {{try_table|end_try|throw_ref}}
; NONE: end_function
define void @jumps() {
  %buf = alloca [1 x %struct.__jmp_buf_tag], align 16
  %value = call i32 @setjmp(ptr %buf) #0
  call void @may_throw()
  ret void
}

declare void @may_throw()
declare i32 @__gxx_wasm_personality_v0(...)
declare ptr @llvm.wasm.get.exception(token)
declare i32 @llvm.wasm.get.ehselector(token)
declare ptr @__cxa_begin_catch(ptr)
declare void @__cxa_end_catch()
declare i32 @setjmp(ptr) #0

attributes #0 = { returns_twice }
