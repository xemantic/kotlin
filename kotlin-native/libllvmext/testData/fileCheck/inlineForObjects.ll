; OPT: --passes=kotlin-inline-for-objects

%struct.TypeInfo = type { ptr, ptr, i32, i32, ptr, ptr, i32, ptr, i32, i32, ptr, ptr, ptr, i32, i32, ptr, ptr, i32 }
@point = internal constant %struct.TypeInfo { ptr @point, ptr null, i32 0, i32 24, ptr null, ptr null, i32 0, ptr null, i32 0, i32 0, ptr null, ptr null, ptr null, i32 0, i32 0, ptr null, ptr null, i32 0 }

declare ptr @AllocInstance(ptr, ptr) nounwind
declare void @EnterFrame(ptr, i32, i32) nounwind
declare void @LeaveFrame(ptr, i32, i32) nounwind
declare void @unknown(ptr)
declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)

define internal ptr @create(i64 %x, ptr %result) {
  %o = call ptr @AllocInstance(ptr @point, ptr %result)
  %f = getelementptr i8, ptr %o, i64 8
  store i64 %x, ptr %f
  ret ptr %o
}

define internal i64 @get(ptr %o) {
  %f = getelementptr i8, ptr %o, i64 8
  %x = load i64, ptr %f
  ret i64 %x
}

; Inlining both functions lets go of the object.
; CHECK-LABEL: define i64 @both(
define i64 @both(i64 %x) {
  ; CHECK-NOT: call {{.*}}@create
  ; CHECK-NOT: call {{.*}}@get
  ; CHECK-NOT: AllocInstance
  ; CHECK: ret i64 %x
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  %o = call ptr @create(i64 %x, ptr %s2)
  %v = call i64 @get(ptr %o)
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret i64 %v
}

; It would not here.
; CHECK-LABEL: define i64 @inVain(
define i64 @inVain(i64 %x) {
  ; CHECK: call ptr @create(
  ; CHECK: call i64 @get(
  %slots = alloca ptr, i32 3
  %s2 = getelementptr i8, ptr %slots, i64 16
  call void @llvm.memset.p0.i64(ptr %slots, i8 0, i64 24, i1 false)
  call void @EnterFrame(ptr %slots, i32 0, i32 3)
  %o = call ptr @create(i64 %x, ptr %s2)
  %v = call i64 @get(ptr %o)
  call void @unknown(ptr %o)
  call void @LeaveFrame(ptr %slots, i32 0, i32 3)
  ret i64 %v
}
