#include "dobby_internal.h"

#include "Interceptor.h"
#include "dobby_patch_lock.h"
#include "InterceptRouting/Routing/FunctionInlineHook/FunctionInlineHookRouting.h"

PUBLIC int DobbyHook(void *address, dobby_dummy_func_t replace_func, dobby_dummy_func_t *origin_func) {
  if (!address) {
    ERROR_LOG("function address is 0x0");
    return RS_FAILED;
  }
  if (!replace_func) {
    ERROR_LOG("replace function is 0x0");
    return RS_FAILED;
  }

#if defined(__APPLE__) && defined(__arm64__)
#if __has_feature(ptrauth_calls)
  address = ptrauth_strip(address, ptrauth_key_asia);
  replace_func = ptrauth_strip(replace_func, ptrauth_key_asia);
#endif
#endif

  // 整段串行化：查重、建 entry、生成 trampoline、写补丁、登记，全部改动 Dobby
  // 的全局状态。不加锁时两个线程会同时通过 find()、各自 push_back 进
  // Interceptor::entries，vector 的 realloc 被并发执行 —— 那正是堆块状态被写坏
  // （Scudo invalid chunk state）的来源。锁必须是递归的，见 dobby_patch_lock.h。
  dobby_lock::PatchGuard patch_guard;

  DLOG(0, "----- [DobbyHook:%p] -----", address);

  // check if already register
  auto entry = Interceptor::SharedInstance()->find((addr_t)address);
  if (entry) {
    ERROR_LOG("%p already been hooked.", address);
    return RS_FAILED;
  }

#if defined(ANDROID)
  // 权限调整挪到查重之后：早前它排在最前面，一次注定失败的重复 hook 也会把目标
  // 页降成 r-x 且永不还原（JIT / 自解压 stub 的页被降权后自写即 SIGSEGV）。
  void *page_align_address = (void *)ALIGN_FLOOR(address, OSMemory::PageSize());
  if (!OSMemory::SetPermission(page_align_address, OSMemory::PageSize(), kReadExecute)) {
    return RS_FAILED;
  }
#endif

  entry = new InterceptEntry(kFunctionInlineHook, (addr_t)address);

  auto *routing = new FunctionInlineHookRouting(entry, replace_func);
  routing->Prepare();

  // 路由建立失败（trampoline 分配不到可执行内存、指令重定位失败）时绝不能往下
  // 走：此时 entry->relocated_addr 还是未初始化值，把它当「原始实现」交给调用方，
  // 替换函数转发时会跳进随机地址。清理掉临时 entry 并如实上报失败。
  if (!routing->DispatchRouting()) {
    ERROR_LOG("DobbyHook %p: dispatch routing failed", address);
    delete routing;
    delete entry;
    return RS_FAILED;
  }

  if (!routing->Commit()) {
    ERROR_LOG("DobbyHook %p: commit (code patch) failed", address);
    delete routing;
    delete entry;
    return RS_FAILED;
  }

  // 补丁已经写进目标入口，此后 relocated_addr 必定有效。
  if (origin_func) {
    *origin_func = (dobby_dummy_func_t)entry->relocated_addr;
  }

  Interceptor::SharedInstance()->add(entry);

  return RS_SUCCESS;
}
