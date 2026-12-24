; OPT: --passes=function(kotlin-shrink-frames)

%Obj = type { ptr }
@constant = internal constant %Obj zeroinitializer

declare void @EnterFrame(ptr, i32, i32) nounwind
declare void @LeaveFrame(ptr, i32, i32) nounwind
declare void @SetCurrentFrame(ptr) nounwind
declare ptr @allocate(ptr)
declare void @gc()
declare void @throw(ptr) noreturn
declare i32 @__gxx_personality_v0(...)
declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)
declare void @llvm.lifetime.start.p0(i64, ptr)
declare void @llvm.lifetime.end.p0(i64, ptr)

; Only constants are stored: no frame.
; CHECK-LABEL: define void @constantsOnly(
define void @constantsOnly() {
  ; CHECK-NOT: EnterFrame
  ; CHECK-NOT: LeaveFrame
  ; CHECK: ret void
  %slots = alloca ptr, i32 4
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 32, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 4)
  store ptr @constant, ptr %s2
  call void @gc()
  call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  ret void
}

; The slot is needed on one path, which returns: the frame moves there.
; CHECK-LABEL: define void @oneOfTwoPaths(
define void @oneOfTwoPaths(i1 %c) {
entry:
  ; CHECK: alloca ptr, i32 3
  ; CHECK-NOT: EnterFrame
  ; CHECK: br i1 %c
  %slots = alloca ptr, i32 6
  %s3 = getelementptr i8, ptr %slots, i64 24
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 48, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 6)
  br i1 %c, label %cold, label %exit
cold:
  ; CHECK: cold:
  ; CHECK: call void @llvm.memset.p0.i64(ptr {{.*}}, i8 0, i64 24, i1 false)
  ; CHECK-NEXT: call void @EnterFrame(ptr {{.*}}, i32 0, i32 3)
  ; CHECK-NEXT: call ptr @allocate(
  %o = call ptr @allocate(ptr %s3)
  call void @gc()
  br label %exit
  ; CHECK: call void @LeaveFrame(
exit:
  ; CHECK: exit:
  ; CHECK-NOT: LeaveFrame
  ; CHECK: ret void
  call void @LeaveFrame(ptr %slots, i32 0, i32 6)
  ret void
}

; Two paths that throw share a slot of a frame that nobody leaves.
; CHECK-LABEL: define void @throwing(
define void @throwing(i32 %x) {
entry:
  ; CHECK: alloca ptr, i32 3
  ; CHECK-NOT: EnterFrame
  ; CHECK: switch
  %slots = alloca ptr, i32 4
  %s2 = getelementptr i8, ptr %slots, i64 16
  %s3 = getelementptr i8, ptr %slots, i64 24
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 32, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 4)
  switch i32 %x, label %exit [ i32 0, label %a
                               i32 1, label %b ]
a:
  ; CHECK: a:
  ; CHECK: call void @EnterFrame(ptr {{.*}}, i32 0, i32 3)
  %oa = call ptr @allocate(ptr %s2)
  call void @throw(ptr %oa)
  unreachable
b:
  ; CHECK: b:
  ; CHECK: call void @EnterFrame(ptr {{.*}}, i32 0, i32 3)
  %ob = call ptr @allocate(ptr %s3)
  call void @throw(ptr %ob)
  unreachable
exit:
  ; CHECK-NOT: LeaveFrame
  ; CHECK: ret void
  call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  ret void
}

; An outer frame is left on a path that throws: this would drop the frame of the path.
; CHECK-LABEL: define void @leaveOnThrowingPath(
define void @leaveOnThrowingPath(i1 %c) {
entry:
  ; CHECK-NOT: llvm.lifetime
  ; CHECK: call void @EnterFrame(
  %slots = alloca ptr, i32 4
  %s2 = getelementptr i8, ptr %slots, i64 16
  %s3 = getelementptr i8, ptr %slots, i64 24
  call void @llvm.lifetime.start.p0(i64 32, ptr %slots)
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 32, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 4)
  %o = call ptr @allocate(ptr %s2)
  br i1 %c, label %throws, label %exit
throws:
  ; CHECK: throws:
  ; CHECK: call void @EnterFrame(
  ; CHECK-NOT: LeaveFrame
  ; CHECK: call void @throw(
  call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  call void @llvm.lifetime.end.p0(i64 32, ptr %slots)
  %e = call ptr @allocate(ptr %s3)
  call void @throw(ptr %e)
  unreachable
exit:
  ; CHECK: exit:
  ; CHECK: call void @LeaveFrame(
  call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  call void @llvm.lifetime.end.p0(i64 32, ptr %slots)
  ret void
}

; The slot is used only after an exception, but then the frame must be entered before the call that throws.
; CHECK-LABEL: define void @catches(
define void @catches(i1 %c) personality ptr @__gxx_personality_v0 {
entry:
  ; CHECK-NOT: EnterFrame
  ; CHECK: br i1 %c
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  br i1 %c, label %try, label %exit
try:
  ; CHECK: try:
  ; CHECK: call void @EnterFrame(
  ; CHECK-NEXT: invoke void @gc()
  invoke void @gc() to label %exit unwind label %pad
pad:
  %lp = landingpad { ptr, i32 } catch ptr null
  call void @SetCurrentFrame(ptr %slots)
  %o = call ptr @allocate(ptr %s2)
  br label %exit
exit:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret void
}

; Entering again without leaving would make the frame its own predecessor.
; CHECK-LABEL: define void @loop(
define void @loop(i32 %n) {
entry:
  ; CHECK: call void @EnterFrame(
  ; CHECK: body:
  ; CHECK-NOT: EnterFrame
  ; CHECK: call void @LeaveFrame(
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  br label %body
body:
  %i = phi i32 [ 0, %entry ], [ %next, %latch ]
  %odd = trunc i32 %i to i1
  br i1 %odd, label %use, label %latch
use:
  %o = call ptr @allocate(ptr %s2)
  br label %latch
latch:
  %next = add i32 %i, 1
  %more = icmp slt i32 %next, %n
  br i1 %more, label %body, label %exit
exit:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret void
}

declare void @throwOutOfBounds() noreturn

; GC can't run before the frame is left, and the function that throws doesn't
; get the object: no frame.
; CHECK-LABEL: define i8 @boundsCheck(
define i8 @boundsCheck(ptr %array, i32 %i) {
  ; CHECK-NOT: EnterFrame
  ; CHECK-NOT: LeaveFrame
  ; CHECK: unreachable
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  %a = load ptr, ptr %array
  store ptr %a, ptr %s2
  %size = load i32, ptr %a
  %ok = icmp ult i32 %i, %size
  br i1 %ok, label %in, label %out
in:
  %element = getelementptr i8, ptr %a, i32 %i
  %v = load i8, ptr %element
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret i8 %v
out:
  call void @throwOutOfBounds()
  unreachable
}

; The function that throws gets the object: the store stays.
; CHECK-LABEL: define void @throwsWithObject(
define void @throwsWithObject(ptr %array, i1 %c) {
  ; CHECK: call void @EnterFrame
  ; CHECK: store ptr %a
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  %a = load ptr, ptr %array
  store ptr %a, ptr %s2
  br i1 %c, label %in, label %out
in:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret void
out:
  call void @throw(ptr %a)
  unreachable
}

; GC may run in the next iteration, while the object is still in use.
; CHECK-LABEL: define void @gcInNextIteration(
define void @gcInNextIteration(ptr %array, i1 %c) {
  ; CHECK: call void @EnterFrame
  ; CHECK: store ptr %a
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  br label %loop
loop:
  call void @gc()
  %a = load ptr, ptr %array
  store ptr %a, ptr %s2
  br i1 %c, label %loop, label %exit
exit:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret void
}

declare void @Kotlin_mm_switchThreadStateNative() nounwind
declare void @Kotlin_mm_switchThreadStateRunnable() nounwind

; GC may look at the frames while C code runs: enter before that.
; CHECK-LABEL: define void @callsC(
define void @callsC(i1 %c) personality ptr @__gxx_personality_v0 {
  ; CHECK: call void @EnterFrame
  ; CHECK: call void @Kotlin_mm_switchThreadStateNative
  ; CHECK-NOT: EnterFrame
  ; CHECK: ret void
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  br i1 %c, label %do, label %exit
do:
  call void @Kotlin_mm_switchThreadStateNative()
  invoke void @gc() to label %ok unwind label %pad
ok:
  call void @Kotlin_mm_switchThreadStateRunnable()
  br label %exit
exit:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret void
pad:
  %lp = landingpad { ptr, i32 } catch ptr null
  call void @Kotlin_mm_switchThreadStateRunnable()
  call void @SetCurrentFrame(ptr %slots)
  %e = call ptr @allocate(ptr %s2)
  call void @throw(ptr %e)
  unreachable
}

; The same after the runtime's function that switches the state got inlined.
; CHECK-LABEL: define void @callsCInlined(
define void @callsCInlined(i1 %c, ptr %state) personality ptr @__gxx_personality_v0 {
  ; CHECK: call void @EnterFrame
  ; CHECK: atomicrmw xchg ptr %state, i32 1
  ; CHECK-NOT: EnterFrame
  ; CHECK: ret void
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  br i1 %c, label %do, label %exit
do:
  %old = atomicrmw xchg ptr %state, i32 1 acq_rel
  invoke void @gc() to label %ok unwind label %pad
ok:
  %old2 = atomicrmw xchg ptr %state, i32 0 acq_rel
  br label %exit
exit:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret void
pad:
  %lp = landingpad { ptr, i32 } catch ptr null
  %old3 = atomicrmw xchg ptr %state, i32 0 acq_rel
  call void @SetCurrentFrame(ptr %slots)
  %e = call ptr @allocate(ptr %s2)
  call void @throw(ptr %e)
  unreachable
}

; The buffer has to be a root only if it grows. Checking its size needs no frame.
; CHECK-LABEL: define void @growsRarely(
define void @growsRarely(ptr %builder, i32 %n) {
entry:
  ; CHECK: alloca ptr, i32 3
  ; CHECK-NOT: EnterFrame
  ; CHECK-NOT: store ptr
  ; CHECK: br i1 %fits
  %slots = alloca ptr, i32 4
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 32, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 4)
  %buffer = load ptr, ptr %builder
  store ptr %buffer, ptr %s2
  %size = load i32, ptr %buffer
  %fits = icmp sle i32 %n, %size
  br i1 %fits, label %done, label %grow
grow:
  ; CHECK: grow:
  ; CHECK: call void @EnterFrame(
  ; CHECK: store ptr %buffer
  ; CHECK: call ptr @allocate
  ; CHECK: call void @LeaveFrame(
  %new = call ptr @allocate(ptr %buffer)
  store ptr %new, ptr %builder
  br label %done
done:
  ; CHECK: done:
  ; CHECK-NOT: LeaveFrame
  ; CHECK: ret void
  call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  ret void
}

; Of two stores to a slot, the last one stays the last.
; CHECK-LABEL: define void @storesInOrder(
define void @storesInOrder(ptr %a, ptr %b, i1 %c) {
entry:
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  store ptr %a, ptr %s2
  store ptr %b, ptr %s2
  br i1 %c, label %slow, label %done
slow:
  ; CHECK: slow:
  ; CHECK: store ptr %b
  ; CHECK-NOT: store ptr %a
  ; CHECK: call void @gc()
  call void @gc()
  br label %done
done:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret void
}

; A thread that runs C code needs its roots in place before: no store may move over the switch.
; CHECK-LABEL: define void @storeBeforeNative(
define void @storeBeforeNative(ptr %buffer, ptr %state, i1 %c) {
entry:
  ; CHECK: store ptr %buffer
  ; CHECK: atomicrmw xchg
  ; CHECK: br i1 %c
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  store ptr %buffer, ptr %s2
  %old = atomicrmw xchg ptr %state, i32 1 seq_cst
  br i1 %c, label %slow, label %done
slow:
  call void @gc()
  br label %done
done:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret void
}
