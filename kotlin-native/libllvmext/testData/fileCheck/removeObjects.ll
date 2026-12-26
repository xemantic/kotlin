; OPT: --passes=function(kotlin-remove-objects)

%struct.TypeInfo = type { ptr, ptr, i32, i32, ptr, ptr, i32, ptr, i32, i32, ptr, ptr, ptr, i32, i32, ptr, ptr, i32 }
@point = internal constant %struct.TypeInfo { ptr @point, ptr null, i32 0, i32 24, ptr null, ptr null, i32 0, ptr null, i32 0, i32 0, ptr null, ptr null, ptr null, i32 0, i32 0, ptr null, ptr null, i32 0 }
@boxRefs = internal constant [1 x i32] [i32 8]
@box = internal constant %struct.TypeInfo { ptr @box, ptr null, i32 0, i32 24, ptr null, ptr @boxRefs, i32 1, ptr null, i32 0, i32 0, ptr null, ptr null, ptr null, i32 0, i32 0, ptr null, ptr null, i32 0 }
@finalized = internal constant %struct.TypeInfo { ptr @finalized, ptr null, i32 0, i32 24, ptr null, ptr null, i32 0, ptr null, i32 0, i32 0, ptr null, ptr null, ptr null, i32 64, i32 0, ptr null, ptr null, i32 0 }

declare ptr @AllocInstance(ptr, ptr) nounwind
declare void @EnterFrame(ptr, i32, i32) nounwind
declare void @LeaveFrame(ptr, i32, i32) nounwind
declare void @SetCurrentFrame(ptr) nounwind
declare void @Kotlin_mm_switchThreadStateNative()
declare void @Kotlin_mm_switchThreadStateRunnable()
declare void @beforeHeapRefUpdateSlowPath(ptr, ptr, i1)
declare ptr @make(ptr)
declare void @gc()
declare void @use(ptr)
declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)
declare void @llvm.lifetime.start.p0(i64, ptr)
declare void @llvm.lifetime.end.p0(i64, ptr)

; No references: plain memory, and nothing for GC.
; CHECK-LABEL: define i64 @local(
define i64 @local(i64 %x) {
  ; CHECK: %object = alloca [24 x i8], align 8
  ; CHECK-NOT: AllocInstance
  ; CHECK: call void @llvm.memset{{.*}}(ptr align 8 %object, i8 0, i64 24, i1 false)
  ; CHECK: store ptr @point, ptr %object
  ; CHECK: store ptr null, ptr %s2
  ; CHECK: ret i64
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  %o = call ptr @AllocInstance(ptr @point, ptr %s2)
  %f = getelementptr i8, ptr %o, i64 8
  store i64 %x, ptr %f
  call void @gc()
  %v = load i64, ptr %f
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret i64 %v
}

; The referenced object stays alive: a frame around everything has it. No barrier
; is needed, and calls aren't tail calls anymore.
; CHECK-LABEL: define i64 @reference(
define i64 @reference(i1 %marking) {
entry:
  ; CHECK: %objectRefs = alloca ptr, i32 3
  ; CHECK: call void @llvm.memset{{.*}}(ptr align 8 %objectRefs, i8 0, i64 24, i1 false)
  ; CHECK: call void @EnterFrame(ptr %objectRefs, i32 0, i32 3)
  ; CHECK: call void @EnterFrame(ptr %slots, i32 0, i32 4)
  %slots = alloca ptr, i32 4
  %s2 = getelementptr i8, ptr %slots, i64 16
  %s3 = getelementptr i8, ptr %slots, i64 24
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 32, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 4)
  %r = call ptr @make(ptr %s2)
  %o = call ptr @AllocInstance(ptr @box, ptr %s3)
  %f = getelementptr i8, ptr %o, i64 8
  br i1 %marking, label %barrier, label %store

barrier:
  ; CHECK-NOT: beforeHeapRefUpdateSlowPath
  call void @beforeHeapRefUpdateSlowPath(ptr %f, ptr %r, i1 false)
  br label %store

store:
  ; CHECK: [[SLOT:%.*]] = getelementptr inbounds{{.*}} i8, ptr %objectRefs, i64 16
  ; CHECK-NEXT: store ptr %r, ptr [[SLOT]]
  ; CHECK-NEXT: store ptr %r, ptr %f
  store atomic ptr %r, ptr %f release, align 8
  ; CHECK-NEXT: {{^}}  call void @gc()
  tail call void @gc()
  %v = load ptr, ptr %f
  %n = load i64, ptr %v
  ; CHECK: call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  ; CHECK-NEXT: call void @LeaveFrame(ptr %objectRefs, i32 0, i32 3)
  ; CHECK-NEXT: ret i64
  call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  ret i64 %n
}

; The slot may hold another object, which has to stay there.
; CHECK-LABEL: define i64 @choice(
define i64 @choice(i1 %c) {
entry:
  %slots = alloca ptr, i32 5
  %s2 = getelementptr i8, ptr %slots, i64 16
  %s3 = getelementptr i8, ptr %slots, i64 24
  %s4 = getelementptr i8, ptr %slots, i64 32
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 40, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 5)
  %other = call ptr @make(ptr %s2)
  br i1 %c, label %new, label %join

new:
  ; CHECK-NOT: AllocInstance
  %o = call ptr @AllocInstance(ptr @point, ptr %s3)
  br label %join

join:
  ; CHECK: [[ROOT:%.*]] = phi ptr [ %other, %entry ], [ null, %new ]
  ; CHECK-NEXT: %p = phi ptr [ %other, %entry ], [ %object, %new ]
  ; CHECK: store ptr [[ROOT]], ptr %s4
  %p = phi ptr [ %other, %entry ], [ %o, %new ]
  store ptr %p, ptr %s4
  call void @gc()
  %f = getelementptr i8, ptr %p, i64 8
  %v = load i64, ptr %f
  call void @LeaveFrame(ptr %slots, i32 0, i32 5)
  ret i64 %v
}

; It isn't known whose reference is stored: the other object needs a barrier.
; CHECK-LABEL: define void @storeAfterChoice(
define void @storeAfterChoice(i1 %c, ptr %r) {
entry:
  %slots = alloca ptr, i32 4
  %s2 = getelementptr i8, ptr %slots, i64 16
  %s3 = getelementptr i8, ptr %slots, i64 24
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 32, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 4)
  %other = call ptr @make(ptr %s2)
  br i1 %c, label %new, label %join

new:
  ; CHECK: call ptr @AllocInstance(ptr @box
  %o = call ptr @AllocInstance(ptr @box, ptr %s3)
  br label %join

join:
  %p = phi ptr [ %other, %entry ], [ %o, %new ]
  %f = getelementptr i8, ptr %p, i64 8
  store ptr %r, ptr %f
  call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  ret void
}

; The object of the last iteration is used as well: two objects at once.
; CHECK-LABEL: define i64 @twoIterations(
define i64 @twoIterations(i64 %n) {
entry:
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  br label %loop

loop:
  %i = phi i64 [ 0, %entry ], [ %next, %loop ]
  %last = phi ptr [ @point, %entry ], [ %o, %loop ]
  ; CHECK: call ptr @AllocInstance(ptr @point
  %o = call ptr @AllocInstance(ptr @point, ptr %s2)
  %f = getelementptr i8, ptr %o, i64 8
  store i64 %i, ptr %f
  %g = getelementptr i8, ptr %last, i64 8
  %v = load i64, ptr %g
  %next = add i64 %i, 1
  %more = icmp slt i64 %next, %n
  br i1 %more, label %loop, label %exit

exit:
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret i64 %v
}

; It leaves the function, or its slot is read, or it has a finalizer.
; CHECK-LABEL: define ptr @stays(
define ptr @stays(ptr %result) {
  ; CHECK: call ptr @AllocInstance(ptr @point, ptr %result)
  ; CHECK: call ptr @AllocInstance(ptr @point
  ; CHECK: call ptr @AllocInstance(ptr @point
  ; CHECK: call ptr @AllocInstance(ptr @finalized
  %slots = alloca ptr, i32 5
  %s2 = getelementptr i8, ptr %slots, i64 16
  %s3 = getelementptr i8, ptr %slots, i64 24
  %s4 = getelementptr i8, ptr %slots, i64 32
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 40, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 5)
  %o1 = call ptr @AllocInstance(ptr @point, ptr %result)
  %o2 = call ptr @AllocInstance(ptr @point, ptr %s2)
  call void @use(ptr %o2)
  %o3 = call ptr @AllocInstance(ptr @point, ptr %s3)
  %r = load ptr, ptr %s3
  %n = load i64, ptr %r
  %o4 = call ptr @AllocInstance(ptr @finalized, ptr %s4)
  call void @LeaveFrame(ptr %slots, i32 0, i32 5)
  ret ptr %o1
}

; The type is known, whatever the header points to. The object may even leave.
; CHECK-LABEL: define i1 @type(
define i1 @type() {
  ; CHECK: icmp eq i64 ptrtoint (ptr @point to i64), ptrtoint (ptr @box to i64)
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  %o = call ptr @AllocInstance(ptr @point, ptr %s2)
  call void @use(ptr %o)
  %header = load atomic i64, ptr %o monotonic, align 8
  %untagged = and i64 %header, -4
  %typeOrMeta = inttoptr i64 %untagged to ptr
  %type = load atomic i64, ptr %typeOrMeta monotonic, align 8
  %is = icmp eq i64 %type, ptrtoint (ptr @box to i64)
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret i1 %is
}

; The thread is not in the runnable state yet: no frame can be entered.
; CHECK-LABEL: define void @calledFromNative(
define void @calledFromNative() {
  ; CHECK-NOT: %objectRefs
  ; CHECK: call ptr @AllocInstance(ptr @box
  %slots = alloca ptr, i32 4
  %s2 = getelementptr i8, ptr %slots, i64 16
  %s3 = getelementptr i8, ptr %slots, i64 24
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 32, i1 false)
  call void @Kotlin_mm_switchThreadStateRunnable()
  call void @EnterFrame(ptr %slots, i32 0, i32 4)
  %r = call ptr @make(ptr %s2)
  %o = call ptr @AllocInstance(ptr @box, ptr %s3)
  %f = getelementptr i8, ptr %o, i64 8
  store ptr %r, ptr %f
  call void @LeaveFrame(ptr %slots, i32 0, i32 4)
  call void @Kotlin_mm_switchThreadStateNative()
  ret void
}

; An object the compiler has put on the stack: GC doesn't need it, but what it
; refers to. As a slot may keep the other one, its memory isn't reused.
; CHECK-LABEL: define void @stackObject(
define void @stackObject() {
  ; CHECK: %objectRefs = alloca ptr, i32 3
  ; CHECK-NOT: call void @llvm.lifetime.end.p0(i64 24, ptr %other)
  ; CHECK: store ptr null, ptr %s2
  ; CHECK: [[SLOT:%.*]] = getelementptr inbounds{{.*}} i8, ptr %objectRefs, i64 16
  ; CHECK-NEXT: store ptr %r, ptr [[SLOT]]
  ; CHECK: store ptr %other, ptr %s4
  %slots = alloca ptr, i32 5
  %s2 = getelementptr i8, ptr %slots, i64 16
  %s3 = getelementptr i8, ptr %slots, i64 24
  %s4 = getelementptr i8, ptr %slots, i64 32
  %o = alloca [24 x i8], align 8
  %other = alloca [24 x i8], align 8
  call void @llvm.lifetime.start.p0(i64 24, ptr %other)
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 40, i1 false)
  call void @llvm.memset.p0.i64(ptr %o, i8 0, i64 24, i1 false)
  store ptr getelementptr (i8, ptr @box, i64 3), ptr %o
  store ptr getelementptr (i8, ptr @point, i64 3), ptr %other
  call void @EnterFrame(ptr %slots, i32 0, i32 5)
  store ptr %o, ptr %s2
  %r = call ptr @make(ptr %s3)
  %f = getelementptr i8, ptr %o, i64 8
  store ptr %r, ptr %f
  store ptr %other, ptr %s4
  call void @use(ptr %other)
  call void @LeaveFrame(ptr %slots, i32 0, i32 5)
  call void @llvm.lifetime.end.p0(i64 24, ptr %other)
  ret void
}
