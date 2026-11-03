#include "dobby_internal.h"

#include "InterceptRouting/InterceptRouting.h"
#include "InterceptRouting/RoutingPlugin/RoutingPlugin.h"

using namespace zz;

void log_hex_format(uint8_t *buffer, uint32_t buffer_size) {
  char output[1024] = {0};
  for (int i = 0; i < buffer_size && i < sizeof(output); i++) {
    snprintf(output + strlen(output), 4, "%02x ", *((uint8_t *)buffer + i));
  }
  DLOG(0, "%s", output);
};

void InterceptRouting::Prepare() {
}

// generate relocated code
bool InterceptRouting::GenerateRelocatedCode() {
  // trampoline buffer 必须先存在：GenerateTrampolineBuffer 可能失败（见那里的
  // 注释），失败时这里是空指针。早前直接解引用，于是「分配不到 16 字节可执行
  // 内存」这种可恢复的错误变成了 SIGSEGV。
  CodeBufferBase *trampoline_buffer = GetTrampolineBuffer();
  if (trampoline_buffer == nullptr) {
    ERROR_LOG("[insn relocate] no trampoline buffer; abort routing");
    return false;
  }

  uint32_t tramp_size = trampoline_buffer->GetBufferSize();
  if (tramp_size == 0) {
    ERROR_LOG("[insn relocate] empty trampoline buffer; abort routing");
    return false;
  }
  // origin_insns 是定长 256 字节（见 InterceptEntry）。超长时 memcpy 会写坏
  // entry 之后的结构体字段，必须在拷贝前挡住。
  if (tramp_size > sizeof(entry_->origin_insns)) {
    ERROR_LOG("[insn relocate] trampoline too large (%u > %zu); abort routing",
              tramp_size, sizeof(entry_->origin_insns));
    return false;
  }

  origin_ = new CodeMemBlock(entry_->patched_addr, tramp_size);
  relocated_ = new CodeMemBlock();

  auto buffer = (void *)entry_->patched_addr;
#if defined(TARGET_ARCH_ARM)
  if (entry_->thumb_mode) {
    buffer = (void *)((addr_t)buffer + 1);
  }
#endif
  GenRelocateCodeAndBranch(buffer, origin_, relocated_);
  if (relocated_->size == 0) {
    ERROR_LOG("[insn relocate]] failed");
    return false;
  }

  // set the relocated instruction address
  entry_->relocated_addr = relocated_->addr;

  // save original prologue
  memcpy((void *)entry_->origin_insns, (void *)origin_->addr, origin_->size);
  entry_->origin_insn_size = origin_->size;

  // log
  DLOG(0, "[insn relocate] origin %p - %d", origin_->addr, origin_->size);
  log_hex_format((uint8_t *)origin_->addr, origin_->size);

  DLOG(0, "[insn relocate] relocated %p - %d", relocated_->addr, relocated_->size);
  log_hex_format((uint8_t *)relocated_->addr, relocated_->size);

  return true;
}

bool InterceptRouting::GenerateTrampolineBuffer(addr_t src, addr_t dst) {
  // if near branch trampoline plugin enabled
  if (RoutingPluginManager::near_branch_trampoline) {
    auto plugin = static_cast<RoutingPluginInterface *>(RoutingPluginManager::near_branch_trampoline);
    if (plugin->GenerateTrampolineBuffer(this, src, dst) == false) {
      DLOG(0, "Failed enable near branch trampoline plugin");
    }
  }

  if (GetTrampolineBuffer() == nullptr) {
    auto tramp_buffer = GenerateNormalTrampolineBuffer(src, dst);
    if (tramp_buffer == nullptr) {
      // 早前这里照样 SetTrampolineBuffer(nullptr) 然后 return true，把失败留给
      // GenerateRelocatedCode() 去空指针解引用。现在如实上报。
      ERROR_LOG("[trampoline] generate trampoline buffer failed");
      return false;
    }
    SetTrampolineBuffer(tramp_buffer);
  }
  return true;
}

// active routing, patch origin instructions as trampoline
bool InterceptRouting::Active() {
  if (trampoline_buffer_ == nullptr) {
    ERROR_LOG("[intercept routing] active without trampoline buffer");
    return false;
  }

  MemoryOperationError err;
  err = DobbyCodePatch((void *)entry_->patched_addr, trampoline_buffer_->GetBuffer(),
                       trampoline_buffer_->GetBufferSize());
  if (err != kMemoryOperationSuccess) {
    ERROR_LOG("[intercept routing] active failed");
    return false;
  }
  DLOG(0, "[intercept routing] active");
  return true;
}

bool InterceptRouting::Commit() {
  return this->Active();
}

#if 0
int InterceptRouting::PredefinedTrampolineSize() {
#if __arm64__
  return 12;
#elif __arm__
  return 8;
#endif
}
#endif

InterceptEntry *InterceptRouting::GetInterceptEntry() {
  return entry_;
};
