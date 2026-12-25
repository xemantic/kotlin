; OPT: --passes=kotlin-remove-acyclic-sp

declare void @external()
define void @Kotlin_mm_safePointFunctionPrologue() {
  ret void
}

; CHECK-LABEL: define internal void @leaf(
; CHECK-NEXT: ret void
define internal void @leaf() {
  call void @Kotlin_mm_safePointFunctionPrologue()
  ret void
}

; CHECK-LABEL: define internal void @recursive(
; CHECK-NEXT: call void @Kotlin_mm_safePointFunctionPrologue()
define internal void @recursive() {
  call void @Kotlin_mm_safePointFunctionPrologue()
  call void @recursive()
  ret void
}

; One of the two is enough.
; CHECK-LABEL: define internal void @ping(
; CHECK-NEXT: call void @Kotlin_mm_safePointFunctionPrologue()
define internal void @ping() {
  call void @Kotlin_mm_safePointFunctionPrologue()
  call void @pong()
  ret void
}
; CHECK-LABEL: define internal void @pong(
; CHECK-NEXT: call void @ping()
define internal void @pong() {
  call void @Kotlin_mm_safePointFunctionPrologue()
  call void @ping()
  ret void
}

; Something may call it by the address, recursively.
; CHECK-LABEL: define internal void @byAddress(
; CHECK-NEXT: call void @Kotlin_mm_safePointFunctionPrologue()
define internal void @byAddress() {
  call void @Kotlin_mm_safePointFunctionPrologue()
  call void @external()
  ret void
}

; CHECK-LABEL: define ptr @root(
; CHECK-NEXT: call void @Kotlin_mm_safePointFunctionPrologue()
define ptr @root() {
  call void @Kotlin_mm_safePointFunctionPrologue()
  call void @leaf()
  call void @recursive()
  call void @ping()
  ret ptr @byAddress
}
