#include "dobby_internal.h"
#include "InterceptRouting/Routing/FunctionInlineHook/FunctionInlineHookRouting.h"

bool FunctionInlineHookRouting::BuildRouting() {
  SetTrampolineTarget((addr_t)replace_func);

  // generate trampoline buffer, run before GenerateRelocatedCode
  addr_t from = entry_->patched_addr;
#if defined(TARGET_ARCH_ARM)
  if (entry_->thumb_mode)
    from += 1;
#endif
  addr_t to = GetTrampolineTarget();

  // 失败时不要把 null buffer 交给 GenerateRelocatedCode —— 它会连大小一起读。
  if (!GenerateTrampolineBuffer(from, to)) {
    return false;
  }
  return GetTrampolineBuffer() != nullptr;
}

bool FunctionInlineHookRouting::DispatchRouting() {
  if (!BuildRouting()) {
    ERROR_LOG("[FunctionInlineHookRouting] build routing failed");
    return false;
  }

  // generate relocated code which size == trampoline size
  return GenerateRelocatedCode();
}
