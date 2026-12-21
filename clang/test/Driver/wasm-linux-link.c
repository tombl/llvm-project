// RUN: %clang -### --target=wasm32-unknown-linux-musl %s 2>&1 \
// RUN:   | FileCheck --check-prefix=EXE %s
// EXE: "-cc1"
// EXE-SAME: "+atomics"
// EXE-SAME: "+bulk-memory"
// EXE: wasm-ld
// EXE-SAME: crt1.o" "--import-memory" "--shared-memory" "--assume-zeroed-memory" "--export-table" "--table-base=3"
// EXE-SAME: "-lc"

// A driver-level partial link must be usable as input to another clang link.
// RUN: %clangxx -### --target=wasm32-unknown-linux-musl -r -pthread %s 2>&1 \
// RUN:   | FileCheck --check-prefix=PARTIAL %s
// PARTIAL: wasm-ld
// PARTIAL-NOT: {{crt1.o|--import-memory|--shared-memory|--assume-zeroed-memory|--export-table|--table-base}}
// PARTIAL-SAME: "-r"
// PARTIAL-NOT: {{-lc|-lpthread|clang_rt|--shared-memory}}

// A build system can still use the driver to select static libraries and
// forward a relocatable link to wasm-ld.
// RUN: %clang -### --target=wasm32-unknown-linux-musl -Wl,-r,--no-gc-sections %s 2>&1 \
// RUN:   | FileCheck --check-prefix=FORWARD %s
// RUN: %clang -### --target=wasm32-unknown-linux-musl -Xlinker --relocatable %s 2>&1 \
// RUN:   | FileCheck --check-prefix=FORWARD %s
// FORWARD: wasm-ld
// FORWARD-SAME: crt1.o"
// FORWARD-NOT: {{--import-memory|--shared-memory|--assume-zeroed-memory|--export-table|--table-base}}
// FORWARD-SAME: "{{-r|--relocatable}}"
// FORWARD-SAME: "-lc"

// RUN: %clang -### --target=wasm32-unknown-linux-musl -shared %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// RUN: %clang -### --target=wasm32-linux-muslwali %s 2>&1 \
// RUN:   | FileCheck --check-prefix=OTHER %s
// OTHER: wasm-ld
// OTHER-NOT: {{--import-memory|--shared-memory|--assume-zeroed-memory|--export-table|--table-base}}

// RUN: %clang -### --target=wasm32-unknown-linux-musl -Wl,--import-table %s 2>&1 \
// RUN:   | FileCheck --check-prefix=TABLE %s
// TABLE: wasm-ld
// TABLE-NOT: --export-table
// TABLE-SAME: "--import-table"

// RUN: %clang -### --target=wasm32-unknown-linux-musl --sysroot=/foo -fsyntax-only %s 2>&1 \
// RUN:   | FileCheck --check-prefix=HEADERS %s
// HEADERS: "-resource-dir" "[[RES:[^"]+]]"
// HEADERS-SAME: "-internal-isystem" "/foo/include/wasm32-linux-musl"
// HEADERS-SAME: "-internal-isystem" "/foo/usr/include"
// HEADERS-SAME: "-internal-isystem" "[[RES]]{{(/|\\)}}include"
