#include "dobby_internal.h"

#include "Interceptor.h"
#include "dobby_patch_lock.h"
#include "InterceptRouting/InterceptRouting.h"
#include "InterceptRouting/Routing/InstructionInstrument/InstructionInstrumentRouting.h"

PUBLIC int DobbyInstrument(void *address, dobby_instrument_callback_t pre_handler) {
  if (!address) {
    ERROR_LOG("address is 0x0.\n");
    return RS_FAILED;
  }
  if (!pre_handler) {
    ERROR_LOG("pre_handler is 0x0.\n");
    return RS_FAILED;
  }

#if defined(__APPLE__) && defined(__arm64__)
#if __has_feature(ptrauth_calls)
  address = ptrauth_strip(address, ptrauth_key_asia);
#endif
#endif

  // 与 DobbyHook 共用 Interceptor::entries 与全局执行内存池，必须共用同一把锁。
  dobby_lock::PatchGuard patch_guard;

  DLOG(0, "\n\n----- [DobbyInstrument:%p] -----", address);

  auto entry = Interceptor::SharedInstance()->find((addr_t)address);
  if (entry) {
    ERROR_LOG("%s already been instrumented.", address);
    return RS_FAILED;
  }

#if defined(ANDROID)
  // 权限调整挪到查重之后：早前排在最前，注定失败的重复 instrument 也会把目标页
  // 强制降成 r-x 且永不还原。
  void *page_align_address = (void *)ALIGN_FLOOR(address, OSMemory::PageSize());
  if (!OSMemory::SetPermission(page_align_address, OSMemory::PageSize(), kReadExecute)) {
    return RS_FAILED;
  }
#endif

  entry = new InterceptEntry(kInstructionInstrument, (addr_t)address);

  auto routing = new InstructionInstrumentRouting(entry, pre_handler, nullptr);
  routing->Prepare();

  if (!routing->DispatchRouting()) {
    ERROR_LOG("DobbyInstrument %p: dispatch routing failed", address);
    delete routing;
    delete entry;
    return RS_FAILED;
  }

  if (!routing->Commit()) {
    ERROR_LOG("DobbyInstrument %p: commit (code patch) failed", address);
    delete routing;
    delete entry;
    return RS_FAILED;
  }

  Interceptor::SharedInstance()->add(entry);

  return RS_SUCCESS;
}
