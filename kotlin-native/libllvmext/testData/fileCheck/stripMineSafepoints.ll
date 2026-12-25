; OPT: -passes=function(kotlin-strip-mine-sp)

declare void @Kotlin_mm_safePointWhileLoopBody()
declare void @Kotlin_mm_safePointFunctionPrologue()
declare void @foo()

; CHECK-LABEL: define i64 @long(
; CHECK: strip:
; CHECK: loop:
; CHECK-NOT: call void @Kotlin_mm_safePoint
; CHECK: strip.check:
; CHECK: icmp eq i32 %strip.next, 256
; CHECK: strip.safepoint:
; CHECK-NEXT: call void @Kotlin_mm_safePointWhileLoopBody()
; CHECK-NEXT: br label %strip
; CHECK: ret i64
define i64 @long(ptr %p, i64 %n) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]
  %sum = phi i64 [ 0, %entry ], [ %sum.next, %loop ]
  call void @Kotlin_mm_safePointWhileLoopBody()
  call void @Kotlin_mm_safePointFunctionPrologue()
  %a = getelementptr i64, ptr %p, i64 %i
  %x = load i64, ptr %a
  %sum.next = add i64 %sum, %x
  %i.next = add i64 %i, 1
  %c = icmp ult i64 %i.next, %n
  br i1 %c, label %loop, label %exit
exit:
  ret i64 %sum.next
}

; CHECK-LABEL: define void @short(
; CHECK-NOT: call void @Kotlin_mm_safePoint
; CHECK: ret void
define void @short(ptr %p) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]
  call void @Kotlin_mm_safePointWhileLoopBody()
  %a = getelementptr i64, ptr %p, i64 %i
  store i64 %i, ptr %a
  %i.next = add i64 %i, 1
  %c = icmp ult i64 %i.next, 100
  br i1 %c, label %loop, label %exit
exit:
  ret void
}

; The call can take long.
; CHECK-LABEL: define void @calls(
; CHECK: loop:
; CHECK-NEXT: phi
; CHECK-NEXT: call void @Kotlin_mm_safePointWhileLoopBody()
; CHECK-NOT: strip
; CHECK: ret void
define void @calls(i64 %n) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]
  call void @Kotlin_mm_safePointWhileLoopBody()
  call void @foo()
  %i.next = add i64 %i, 1
  %c = icmp ult i64 %i.next, %n
  br i1 %c, label %loop, label %exit
exit:
  ret void
}

; Never ends, with two ways back: still lets GC run.
; CHECK-LABEL: define void @forever(
; CHECK: strip.safepoint:
; CHECK-NEXT: call void @Kotlin_mm_safePointWhileLoopBody()
define void @forever(ptr %p) {
entry:
  br label %loop
loop:
  %v = phi i64 [ 0, %entry ], [ 1, %a ], [ %v2, %b ]
  call void @Kotlin_mm_safePointWhileLoopBody()
  %x = load volatile i64, ptr %p
  %c = icmp eq i64 %x, %v
  br i1 %c, label %a, label %b
a:
  br label %loop
b:
  %v2 = add i64 %v, 3
  br label %loop
}

; The safepoint is the first instruction of the loop.
; CHECK-LABEL: define void @first(
; CHECK: loop:
; CHECK-NEXT: %strip.count = phi i32
; CHECK: strip.check:
; CHECK: icmp eq i32 %strip.next, 256
; CHECK: strip.safepoint:
; CHECK-NEXT: call void @Kotlin_mm_safePointWhileLoopBody()
define void @first(ptr %p) {
entry:
  br label %loop
loop:
  call void @Kotlin_mm_safePointWhileLoopBody()
  %x = load volatile i64, ptr %p
  %c = icmp eq i64 %x, 0
  br i1 %c, label %exit, label %loop
exit:
  ret void
}
