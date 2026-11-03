#pragma once

#include "InterceptEntry.h"
#include "MemoryAllocator/AssemblyCodeBuilder.h"
#include "InstructionRelocation/InstructionRelocation.h"
#include "TrampolineBridge/Trampoline/Trampoline.h"

class InterceptRouting {
public:
  explicit InterceptRouting(InterceptEntry *entry) : entry_(entry) {
    entry->routing = this;

    origin_ = nullptr;
    relocated_ = nullptr;

    trampoline_ = nullptr;
    trampoline_buffer_ = nullptr;
    trampoline_target_ = 0;
  }

  // 返回值表示路由是否完整建立（trampoline + 重定位代码都成功）。
  //
  // 早前这里是 void，于是 GenerateRelocatedCode() 的失败被静默丢弃，
  // DobbyHook 仍然返回 RS_SUCCESS，并把（未初始化的）relocated_addr 当作
  // 「原始实现」交给调用方 —— 替换实现转发时跳进随机地址。
  virtual bool DispatchRouting() = 0;

  virtual void Prepare();

  // true 表示补丁已真的写进目标入口。
  virtual bool Active();

  // 真正提交：Active() 之后才把 entry 登记进 Interceptor。失败时不登记。
  bool Commit();

  InterceptEntry *GetInterceptEntry();

  void SetTrampolineBuffer(CodeBufferBase *buffer) {
    trampoline_buffer_ = buffer;
  }

  CodeBufferBase *GetTrampolineBuffer() {
    return trampoline_buffer_;
  }

  void SetTrampolineTarget(addr_t address) {
    trampoline_target_ = address;
  }

  addr_t GetTrampolineTarget() {
    return trampoline_target_;
  }

protected:
  bool GenerateRelocatedCode();

  bool GenerateTrampolineBuffer(addr_t src, addr_t dst);

protected:
  InterceptEntry *entry_;

  CodeMemBlock *origin_;
  CodeMemBlock *relocated_;

  CodeMemBlock *trampoline_;
  // trampoline buffer before active
  CodeBufferBase *trampoline_buffer_;
  addr_t trampoline_target_;
};
