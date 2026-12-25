// Linux uses Wasm EH for exceptions and setjmp/longjmp, which the backend selects
// from the triple. C has no landing pads unless it asks for them.
// RUN: %clang -### --target=wasm32-unknown-linux-musl -c %s 2>&1 \
// RUN:   | FileCheck --check-prefix=LINUX %s
// RUN: %clang -### --target=wasm64-unknown-linux-musl -c %s 2>&1 \
// RUN:   | FileCheck --check-prefix=LINUX %s
// LINUX-NOT: "-fexceptions"
// LINUX: "-target-feature" "+exception-handling" "-target-feature" "+multivalue" "-target-feature" "+reference-types" "-exception-model=wasm"
// LINUX-NOT: "-fexceptions"

// RUN: %clang -### --target=wasm32-linux-muslwali -c %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// RUN: %clang -### --target=wasm32-wasip1 -c %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// RUN: %clang -### --target=wasm32-unknown-unknown -c %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// RUN: %clang -### --target=wasm32-unknown-emscripten -c %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// OTHER: "-cc1"
// OTHER-NOT: {{exception-handling|-exception-model}}

// RUN: not %clang -### --target=wasm32-unknown-linux-musl -mno-exception-handling -c %s 2>&1 \
// RUN:   | FileCheck --check-prefix=NO-EH %s
// NO-EH: invalid argument '--target=wasm32-unknown-linux-musl' not allowed with '-mno-exception-handling'

// RUN: not %clang -### --target=wasm32-unknown-linux-musl -mllvm -enable-emscripten-sjlj -c %s 2>&1 \
// RUN:   | FileCheck --check-prefix=EMSCRIPTEN %s
// EMSCRIPTEN: invalid argument '--target=wasm32-unknown-linux-musl' not allowed with '-enable-emscripten-sjlj'

// The assembler accepts what the compiler generates.
// RUN: %clang -### --target=wasm32-unknown-linux-musl -c -x assembler %s 2>&1 \
// RUN:   | FileCheck --check-prefix=ASM %s
// ASM: "-cc1as"
// ASM-SAME: "-target-feature" "+atomics" "-target-feature" "+exception-handling"
