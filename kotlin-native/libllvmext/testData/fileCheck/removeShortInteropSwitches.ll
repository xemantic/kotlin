; OPT: --passes=kotlin-remove-short-interop-switches

@knifunptr_load = global ptr @load
@knifunptr_written = global ptr @load
@other = global ptr @load

declare void @external()
declare i32 @__gxx_personality_v0(...)
declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)
define void @Kotlin_mm_switchThreadStateNative() {
  ret void
}
define void @Kotlin_mm_switchThreadStateRunnable() {
  ret void
}

define internal i32 @load(ptr %p) {
  %v = load atomic i32, ptr %p acquire, align 4
  ret i32 %v
}
define i32 @bridge(ptr %p) {
  %f = load ptr, ptr @knifunptr_load
  %v = tail call i32 %f(ptr %p)
  ret i32 %v
}
define i32 @bridgeToWritten(ptr %p) {
  store ptr %p, ptr @knifunptr_written
  %f = load ptr, ptr @knifunptr_written
  %v = tail call i32 %f(ptr %p)
  ret i32 %v
}
define i32 @bridgeToOther(ptr %p) {
  %f = load ptr, ptr @other
  %v = tail call i32 %f(ptr %p)
  ret i32 %v
}
define void @callsExternal() {
  call void @external()
  ret void
}
define void @recursive() {
  call void @recursive()
  ret void
}
define void @loops() {
entry:
  br label %loop
loop:
  br label %loop
}
define void @clear(ptr %p) {
  call void @llvm.memset.p0.i64(ptr %p, i8 0, i64 64, i1 false)
  ret void
}
define void @clearMany(ptr %p, i64 %n) {
  call void @llvm.memset.p0.i64(ptr %p, i8 0, i64 %n, i1 false)
  ret void
}

; CHECK-LABEL: define i32 @callsBridge(
; CHECK-NEXT: %v = call i32 @bridge(ptr %p)
; CHECK-NEXT: ret i32 %v
define i32 @callsBridge(ptr %p) {
  call void @Kotlin_mm_switchThreadStateNative()
  %v = call i32 @bridge(ptr %p)
  call void @Kotlin_mm_switchThreadStateRunnable()
  ret i32 %v
}

; CHECK-LABEL: define i32 @invokesBridge(
; CHECK-NOT: switchThreadState
; CHECK: call i32 @bridge(ptr %p)
; CHECK-NOT: call void @Kotlin_mm_switchThreadStateRunnable()
; CHECK: ret i32 %v
define i32 @invokesBridge(ptr %p) personality ptr @__gxx_personality_v0 {
entry:
  call void @Kotlin_mm_switchThreadStateNative()
  %v = invoke i32 @bridge(ptr %p) to label %success unwind label %handler
success:
  call void @Kotlin_mm_switchThreadStateRunnable()
  ret i32 %v
handler:
  %e = landingpad { ptr, i32 } catch ptr null
  call void @Kotlin_mm_switchThreadStateRunnable()
  unreachable
}

; CHECK-LABEL: define void @callsClear(
; CHECK-NEXT: call void @clear(ptr %p)
; CHECK-NEXT: ret void
define void @callsClear(ptr %p) {
  call void @Kotlin_mm_switchThreadStateNative()
  call void @clear(ptr %p)
  call void @Kotlin_mm_switchThreadStateRunnable()
  ret void
}

; CHECK-LABEL: define void @keeps(
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateNative()
; CHECK-NEXT: call void @external()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateRunnable()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateNative()
; CHECK-NEXT: call void @callsExternal()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateRunnable()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateNative()
; CHECK-NEXT: call void @recursive()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateRunnable()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateNative()
; CHECK-NEXT: call void @loops()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateRunnable()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateNative()
; CHECK-NEXT: call void @clearMany(ptr %p, i64 %n)
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateRunnable()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateNative()
; CHECK-NEXT: %v = call i32 @bridgeToWritten(ptr %p)
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateRunnable()
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateNative()
; CHECK-NEXT: %w = call i32 @bridgeToOther(ptr %p)
; CHECK-NEXT: call void @Kotlin_mm_switchThreadStateRunnable()
; CHECK-NEXT: ret void
define void @keeps(ptr %p, i64 %n) {
  call void @Kotlin_mm_switchThreadStateNative()
  call void @external()
  call void @Kotlin_mm_switchThreadStateRunnable()
  call void @Kotlin_mm_switchThreadStateNative()
  call void @callsExternal()
  call void @Kotlin_mm_switchThreadStateRunnable()
  call void @Kotlin_mm_switchThreadStateNative()
  call void @recursive()
  call void @Kotlin_mm_switchThreadStateRunnable()
  call void @Kotlin_mm_switchThreadStateNative()
  call void @loops()
  call void @Kotlin_mm_switchThreadStateRunnable()
  call void @Kotlin_mm_switchThreadStateNative()
  call void @clearMany(ptr %p, i64 %n)
  call void @Kotlin_mm_switchThreadStateRunnable()
  call void @Kotlin_mm_switchThreadStateNative()
  %v = call i32 @bridgeToWritten(ptr %p)
  call void @Kotlin_mm_switchThreadStateRunnable()
  call void @Kotlin_mm_switchThreadStateNative()
  %w = call i32 @bridgeToOther(ptr %p)
  call void @Kotlin_mm_switchThreadStateRunnable()
  ret void
}
