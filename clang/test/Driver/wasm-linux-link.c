// RUN: %clang -### --target=wasm32-unknown-linux-musl %s 2>&1 \
// RUN:   | FileCheck --check-prefix=EXE %s
// EXE: "-cc1"
// EXE-SAME: "+atomics"
// EXE-SAME: "+bulk-memory"
// EXE: wasm-ld
// EXE-SAME: "-m" "wasm32linux"
// EXE-SAME: crt1.o" "--max-memory=268435456" "-z" "stack-size=8388608"
// EXE-SAME: "-lc"

// The caller's options come after the defaults, so they win.
// RUN: %clang -### --target=wasm32-unknown-linux-musl %s 2>&1 \
// RUN:   -Wl,--max-memory=1073741824 -Wl,-z,stack-size=65536 \
// RUN:   | FileCheck --check-prefix=CALLER %s
// RUN: %clang -### --target=wasm32-unknown-linux-musl %s 2>&1 \
// RUN:   -Xlinker --max-memory=1073741824 -Xlinker -z -Xlinker stack-size=65536 \
// RUN:   | FileCheck --check-prefix=CALLER %s
// CALLER: "--max-memory=268435456" "-z" "stack-size=8388608"
// CALLER-SAME: "--max-memory=1073741824" "-z" "stack-size=65536"

// RUN: %clang -### --target=wasm32-unknown-linux-musl -Wl,--no-growable-memory %s 2>&1 \
// RUN:   | FileCheck --check-prefix=FIXED %s
// FIXED: wasm-ld
// FIXED-NOT: --max-memory
// FIXED-SAME: "--no-growable-memory"

// A driver-level partial link must be usable as input to another clang link.
// RUN: %clangxx -### --target=wasm32-unknown-linux-musl -r -pthread %s 2>&1 \
// RUN:   | FileCheck --check-prefix=PARTIAL %s
// PARTIAL: wasm-ld
// PARTIAL-NOT: {{crt1.o|--max-memory|stack-size}}
// PARTIAL-SAME: "-r"
// PARTIAL-NOT: {{-lc|-lpthread|clang_rt}}

// A build system can still use the driver to select static libraries and
// forward a relocatable link to wasm-ld.
// RUN: %clang -### --target=wasm32-unknown-linux-musl -Wl,-r,--no-gc-sections %s 2>&1 \
// RUN:   | FileCheck --check-prefix=FORWARD %s
// RUN: %clang -### --target=wasm32-unknown-linux-musl -Xlinker --relocatable %s 2>&1 \
// RUN:   | FileCheck --check-prefix=FORWARD %s
// FORWARD: wasm-ld
// FORWARD-SAME: crt1.o"
// FORWARD-NOT: {{--max-memory|stack-size}}
// FORWARD-SAME: "{{-r|--relocatable}}"
// FORWARD-SAME: "-lc"

// Shared libraries and the programs that use them.
// RUN: %clang -### --target=wasm32-unknown-linux-musl -shared %s 2>&1 \
// RUN:   | FileCheck --check-prefix=SHARED %s
// SHARED: wasm-ld
// SHARED-SAME: "-m" "wasm32linux"
// SHARED-NOT: {{crt1.o|--max-memory|stack-size|dynamic-linker}}
// SHARED-SAME: "-shared"
// SHARED-SAME: "-lc"
// RUN: %clang -### --target=wasm32-unknown-linux-musl -pie -rdynamic %s 2>&1 \
// RUN:   | FileCheck --check-prefix=PIE %s
// PIE: wasm-ld
// PIE-SAME: "-m" "wasm32linux"
// PIE-SAME: Scrt1.o" "-pie" "--export-dynamic" "-dynamic-linker" "/lib/ld-musl-wasm32.so.1"
// PIE-SAME: "--max-memory=268435456"
// PIE-NOT: stack-size
// PIE-SAME: "-lc"
// RUN: %clang -### --target=wasm32-unknown-linux-musl -pie -static %s 2>&1 \
// RUN:   | FileCheck --check-prefix=EXE %s

// RUN: %clang -### --target=wasm32-linux-muslwali %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// RUN: %clang -### --target=wasm32-wasip1 %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// RUN: %clang -### --target=wasm32-unknown-unknown %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// OTHER: wasm-ld
// OTHER-SAME: "-m" "wasm32"
// OTHER-NOT: {{--import-memory|--shared-memory|--import-table|--table-base|--max-memory|stack-size}}

// RUN: %clang -### --target=wasm32-unknown-linux-musl --sysroot=/foo -fsyntax-only %s 2>&1 \
// RUN:   | FileCheck --check-prefix=HEADERS %s
// HEADERS: "-resource-dir" "[[RES:[^"]+]]"
// HEADERS-SAME: "-internal-isystem" "/foo/include/wasm32-linux-musl"
// HEADERS-SAME: "-internal-isystem" "/foo/usr/include"
// HEADERS-SAME: "-internal-isystem" "[[RES]]{{(/|\\)}}include"
