; OPT: -passes=function(kotlin-hoist-array-lengths)

declare void @Kotlin_mm_safePointWhileLoopBody()
declare void @ThrowArrayIndexOutOfBoundsException()
declare void @foo()

; The second length is loaded after a check, and behind a safepoint.
; CHECK-LABEL: define i32 @two(
; CHECK: entry:
; CHECK-DAG: load i32, ptr %a.length, align 8
; CHECK-DAG: load i32, ptr %b.length, align 8
; CHECK: br label %loop
; CHECK: loop:
; CHECK-NOT: load i32, ptr %{{.*}}.length
; CHECK: ret i32
define i32 @two(ptr %a, ptr %b, i32 %n) {
entry:
  %a.length = getelementptr i8, ptr %a, i64 8
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %next ]
  %sum = phi i32 [ 0, %entry ], [ %sum.next, %next ]
  call void @Kotlin_mm_safePointWhileLoopBody()
  %a.n = load i32, ptr %a.length, align 8, !tbaa !0
  %a.ok = icmp ult i32 %i, %a.n
  br i1 %a.ok, label %second, label %throw
second:
  %b.length = getelementptr i8, ptr %b, i64 8
  %b.n = load i32, ptr %b.length, align 8, !tbaa !0
  %b.ok = icmp ult i32 %i, %b.n
  br i1 %b.ok, label %next, label %throw
next:
  %sum.next = add i32 %sum, %i
  %i.next = add i32 %i, 1
  %c = icmp slt i32 %i.next, %n
  br i1 %c, label %loop, label %exit
throw:
  call void @ThrowArrayIndexOutOfBoundsException()
  unreachable
exit:
  ret i32 %sum.next
}

; `%a` might be null, or something else than an array, if the condition is false.
; CHECK-LABEL: define void @conditional(
; CHECK: then:
; CHECK-NEXT: load i32, ptr %a.length
; CHECK: ret void
define void @conditional(ptr %a, i1 %p, i32 %n) {
entry:
  %a.length = getelementptr i8, ptr %a, i64 8
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %next ]
  br i1 %p, label %then, label %next
then:
  %a.n = load i32, ptr %a.length, align 8, !tbaa !0
  %a.ok = icmp ult i32 %i, %a.n
  br i1 %a.ok, label %next, label %throw
next:
  %i.next = add i32 %i, 1
  %c = icmp slt i32 %i.next, %n
  br i1 %c, label %loop, label %exit
throw:
  call void @ThrowArrayIndexOutOfBoundsException()
  unreachable
exit:
  ret void
}

; The function called first might throw if `%a` is not an array.
; CHECK-LABEL: define void @afterCall(
; CHECK: call void @foo()
; CHECK-NEXT: load i32, ptr %a.length
; CHECK: ret void
define void @afterCall(ptr %a, i32 %n) {
entry:
  %a.length = getelementptr i8, ptr %a, i64 8
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %next ]
  call void @foo()
  %a.n = load i32, ptr %a.length, align 8, !tbaa !0
  %a.ok = icmp ult i32 %i, %a.n
  br i1 %a.ok, label %next, label %throw
next:
  %i.next = add i32 %i, 1
  %c = icmp slt i32 %i.next, %n
  br i1 %c, label %loop, label %exit
throw:
  call void @ThrowArrayIndexOutOfBoundsException()
  unreachable
exit:
  ret void
}

; An ordinary field can change.
; CHECK-LABEL: define void @field(
; CHECK: loop:
; CHECK: load i32, ptr %a
; CHECK: ret void
define void @field(ptr %a, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %next ]
  call void @Kotlin_mm_safePointWhileLoopBody()
  %a.n = load i32, ptr %a, align 8, !tbaa !6
  %a.ok = icmp ult i32 %i, %a.n
  br i1 %a.ok, label %next, label %throw
next:
  %i.next = add i32 %i, 1
  %c = icmp slt i32 %i.next, %n
  br i1 %c, label %loop, label %exit
throw:
  call void @ThrowArrayIndexOutOfBoundsException()
  unreachable
exit:
  ret void
}

!0 = !{!1, !5, i64 8}
!1 = !{!"_ZTS11ArrayHeader", !2, i64 0, !5, i64 8}
!2 = !{!"any pointer", !3, i64 0}
!3 = !{!"omnipotent char", !4, i64 0}
!4 = !{!"Simple C++ TBAA"}
!5 = !{!"int", !3, i64 0}
!6 = !{!5, !5, i64 0}
