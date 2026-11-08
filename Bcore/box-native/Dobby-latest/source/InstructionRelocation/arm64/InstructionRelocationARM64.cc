#include "platform_macro.h"

#if defined(TARGET_ARCH_ARM64)

#include "InstructionRelocation/arm64/InstructionRelocationARM64.h"

#include "dobby_internal.h"

#include "core/arch/arm64/registers-arm64.h"
#include "core/assembler/assembler-arm64.h"
#include "core/codegen/codegen-arm64.h"

#include "inst_constants.h"
#include "inst_decode_encode_kit.h"

using namespace zz::arm64;

#if defined(DOBBY_DEBUG)
#define debug_nop() _ nop()
#else
#define debug_nop()
#endif

#define arm64_trunc_page(x) ((x) & (~(0x1000 - 1)))
#define arm64_round_page(x) trunc_page((x) + (0x1000 - 1))

typedef struct {
  addr_t mapped_addr;

  uint8_t *buffer;
  uint8_t *buffer_cursor;
  size_t buffer_size;

  vmaddr_t src_vmaddr;
  vmaddr_t dst_vmaddr;

  CodeMemBlock *origin;
  CodeMemBlock *relocated;

  tinystl::unordered_map<off_t, off_t> relocated_offset_map;

  tinystl::unordered_map<vmaddr_t, AssemblerPseudoLabel *> label_map;

} relo_ctx_t;

// ---

addr_t relo_cur_src_vmaddr(relo_ctx_t *ctx) {
  return ctx->src_vmaddr + (ctx->buffer_cursor - ctx->buffer);
}

addr_t relo_cur_dst_vmaddr(relo_ctx_t *ctx, TurboAssembler *assembler) {
  return ctx->dst_vmaddr + assembler->GetCodeBuffer()->GetBufferSize();
}

addr_t relo_src_offset_to_vmaddr(relo_ctx_t *ctx, off_t offset) {
  return ctx->src_vmaddr + offset;
}

addr_t relo_dst_offset_to_vmaddr(relo_ctx_t *ctx, off_t offset) {
  return ctx->dst_vmaddr + offset;
}

// ---

#if 0
bool has_relo_label_at(relo_ctx_t *ctx, vmaddr_t addr) {
  if (ctx->label_map.count(addr)) {
    return true;
  }
  return false;
}

AssemblerPseudoLabel *relo_label_create_or_get(relo_ctx_t *ctx, vmaddr_t addr) {
  if (!ctx->label_map.count(addr)) {
    auto *label = new AssemblerPseudoLabel(addr);
    ctx->label_map[addr] = label;
  }
  return ctx->label_map[addr];
}

int64_t relo_label_link_offset(relo_ctx_t *ctx, pcrel_type_t pcrel_type, int64_t offset) {
  auto is_offset_undefined = [ctx](int64_t offset) -> bool {
    if (ctx->buffer_cursor + offset < ctx->buffer || ctx->buffer_cursor + offset > ctx->buffer + ctx->buffer_size) {
      return true;
    }
    return false;
  };

  auto is_offset_uninitialized = [ctx](int64_t offset) -> bool {
    if (ctx->buffer_cursor + offset > ctx->buffer && ctx->buffer_cursor + offset < ctx->buffer + ctx->buffer_size) {
      if (!ctx->relocated_offset_map.count(ctx->buffer_cursor + offset - ctx->buffer_cursor))
        return true;
    }
    return false;
  };

  addr_t label_vmaddr = relo_cur_src_vmaddr(ctx) + offset;
  if (pcrel_type == RELO_ARM64_RELOC_PAGE21) {
    label_vmaddr = arm64_trunc_page(label_vmaddr);
  }

  auto *label = relo_label_create_or_get(ctx, label_vmaddr);
  if (is_offset_undefined(offset)) { // pc relative target is beyond our scope
    label->link_to(AssemblerPseudoLabel::kLabelImm19, relo_cur_src_vmaddr(ctx), (addr_t)ctx->buffer_cursor - ctx->mapped_addr);
    return 0;
  } else if (is_offset_uninitialized(offset)) { // pc relative target is in our control, but not handle yet
    label->link_to(AssemblerPseudoLabel::kLabelImm19, relo_cur_src_vmaddr(ctx), (addr_t)ctx->buffer_cursor - ctx->mapped_addr);
    return 0;
  } else { // pc relative target is already handled
    off_t off = ctx->buffer_cursor + offset - ctx->buffer;
    off_t relocated_off = label->relocated_pos();
    int64_t new_offset = relo_dst_offset_to_vmaddr(ctx, relocated_off) - relo_src_offset_to_vmaddr(ctx, off);
    return new_offset;
  }
}
#endif

// ---

static inline bool inst_is_b_bl(uint32_t instr) {
  return (instr & UnconditionalBranchFixedMask) == UnconditionalBranchFixed;
}

static inline bool inst_is_ldr_literal(uint32_t instr) {
  return ((instr & LoadRegLiteralFixedMask) == LoadRegLiteralFixed);
}

static inline bool inst_is_adr(uint32_t instr) {
  return (instr & PCRelAddressingFixedMask) == PCRelAddressingFixed && (instr & PCRelAddressingMask) == ADR;
}

static inline bool inst_is_adrp(uint32_t instr) {
  return (instr & PCRelAddressingFixedMask) == PCRelAddressingFixed && (instr & PCRelAddressingMask) == ADRP;
}

static inline bool inst_is_b_cond(uint32_t instr) {
  return (instr & ConditionalBranchFixedMask) == ConditionalBranchFixed;
}

static inline bool inst_is_compare_b(uint32_t instr) {
  return (instr & CompareBranchFixedMask) == CompareBranchFixed;
}

static inline bool inst_is_test_b(uint32_t instr) {
  return (instr & TestBranchFixedMask) == TestBranchFixed;
}

// LDR / PRFM (literal) 的 opc(30:31) 与 V(26) 决定「载入多宽、是否符号扩展、写
// 哪个寄存器堆」。重定位的做法是把「PC 相对字面量」改写成「先把目标地址装进
// TMP_REG_0，再从 [TMP_REG_0 + 0] 载入」，因此必须按原编码复现出对应的
// load/store 操作码与目标寄存器，否则读出来的宽度或寄存器堆就是错的。
//
// 用 LoadStoreOp（只有 size/V/opc 三个字段、不含 0x39000000 基址）而不是
// LoadStoreUnsignedOffset：Assembler::LoadStore 会自己补上基址，两者混用虽然
// 数值上等价，但类型不通。
//
// 返回 false 只表示 V=1 && opc=11，即架构保留编码。
//
// 这里通用寄存器用 W()/X()/Q() 这三个既有宏（registers-arm64.h 末尾定义），
// SIMD 的 S/D 没有对应宏，走刚补的 CPURegister::S()/D()。
static inline bool ldr_literal_load_target(uint32_t instr, LoadStoreOp *op, CPURegister *rt) {
  const int code = decode_rt(instr);
  const char opc = bits(instr, 30, 31);
  const char V = bit(instr, 26);

  if (V == 0) {
    switch (opc) {
    case 0b00:
      *op = LDR_w; // LDR  Wt，32 位零扩展
      *rt = W(code);
      return true;
    case 0b01:
      *op = LDR_x; // LDR  Xt，64 位
      *rt = X(code);
      return true;
    case 0b10:
      *op = LDRSW; // LDRSW Xt，读 32 位符号扩展到 64 位
      *rt = X(code);
      return true;
    default:
      // PRFM (literal)：这条指令的 Rt 位域放的是 prfop（预取目标与 cache
      // 级别），不是寄存器号。LoadStore 写 Rt 的也正是同一个位域，所以把
      // prfop 原样当作 code 传进去，编码就能原样复现。
      *op = PRFM;
      *rt = X(code);
      return true;
    }
  }

  switch (opc) {
  case 0b00:
    *op = LDR_s; // LDR St
    *rt = CPURegister::S(code);
    return true;
  case 0b01:
    *op = LDR_d; // LDR Dt
    *rt = CPURegister::D(code);
    return true;
  case 0b10:
    *op = LDR_q; // LDR Qt
    *rt = Q(code);
    return true;
  default:
    return false;
  }
}

// ---

int relo_relocate(relo_ctx_t *ctx, bool branch) {
  int relocated_insn_count = 0;

  TurboAssembler turbo_assembler_(0);
#define _ turbo_assembler_.

  auto relocated_buffer = turbo_assembler_.GetCodeBuffer();

  while (ctx->buffer_cursor < ctx->buffer + ctx->buffer_size) {
    uint32_t orig_off = ctx->buffer_cursor - ctx->buffer;
    uint32_t relocated_off = relocated_buffer->GetBufferSize();
    ctx->relocated_offset_map[orig_off] = relocated_off;

#if 0
    vmaddr_t inst_vmaddr = 0;
    inst_vmaddr = relo_cur_src_vmaddr(ctx);
    if (has_relo_label_at(ctx, inst_vmaddr)) {
      auto *label = relo_label_create_or_get(ctx, inst_vmaddr);
      label->bind_to(inst_vmaddr);
    }
#endif

    arm64_inst_t inst = *(arm64_inst_t *)ctx->buffer_cursor;
    if (inst_is_b_bl(inst)) {
      DLOG(0, "%d:relo <b_bl> at %p", relocated_insn_count++, relo_cur_src_vmaddr(ctx));

      int64_t offset = decode_imm26_offset(inst);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + offset;

      RelocLabel *dst_label = new RelocLabel(dst_vmaddr);
      _ AppendRelocLabel(dst_label);

      {
        _ Ldr(TMP_REG_0, dst_label);
        if ((inst & UnconditionalBranchMask) == BL) {
          _ blr(TMP_REG_0);
        } else {
          _ br(TMP_REG_0);
        }
      }

    } else if (inst_is_ldr_literal(inst)) {
      DLOG(0, "%d:relo <ldr_literal> at %p", relocated_insn_count++, relo_cur_src_vmaddr(ctx));

      int64_t offset = decode_imm19_offset(inst);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + offset;

      LoadStoreOp load_op = LDR_x;
      CPURegister load_rt = X(0);

      if (ldr_literal_load_target(inst, &load_op, &load_rt)) {
        // 注意这里必须重算地址：重定位后的代码不在原地址上，原指令里的
        // PC 相对偏移已经失效，直接照抄会让 PRFM/LDR 读到错误的位置。
        _ Mov(TMP_REG_0, dst_vmaddr);
        _ load_store(load_op, load_rt, MemOperand(TMP_REG_0, 0));
      } else {
        // V=1 且 opc=0b11 是架构保留编码，正常编译器不会生成。
        //
        // 这里原本是 UNIMPLEMENTED()，而它的实现是 FATAL + assert(0)：只要撞上
        // 一条我们解读不了的指令，整个宿主进程就被 abort 掉（问题 D 的现场正是
        // 这条路径上的另一处断言）。插桩是「能装就装、装不了就跳过」的尽力而为
        // 操作，让一条不认识的指令杀掉宿主应用是不可接受的，所以改成返回错误，
        // 由 GenRelocateCode 上报失败，让调用方跳过这个站点。
        ERROR_LOG("[insn relocate] reserved ldr-literal encoding %08x at %p; abort relocation",
                  (uint32_t)inst, (void *)relo_cur_src_vmaddr(ctx));
        return -1;
      }
    } else if (inst_is_adr(inst)) {
      DLOG(0, "%d:relo <adr> at %p", relocated_insn_count++, relo_cur_src_vmaddr(ctx));

      int64_t offset = decode_immhi_immlo_offset(inst);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + offset;

      int rd = decode_rd(inst);

      {
        _ Mov(X(rd), dst_vmaddr);
        ;
      }
    } else if (inst_is_adrp(inst)) {
      DLOG(0, "%d:relo <adrp> at %p", relocated_insn_count++, relo_cur_src_vmaddr(ctx));

      int64_t offset = decode_immhi_immlo_zero12_offset(inst);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + offset;
      dst_vmaddr = arm64_trunc_page(dst_vmaddr);

      int rd = decode_rd(inst);

      {
        _ Mov(X(rd), dst_vmaddr);
        ;
      }
    } else if (inst_is_b_cond(inst)) {
      DLOG(0, "%d:relo <b_cond> at %p", relocated_insn_count++, relo_cur_src_vmaddr(ctx));

      int64_t offset = decode_imm19_offset(inst);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + offset;

      arm64_inst_t branch_instr = inst;
      {
        char cond = bits(inst, 0, 3);
        cond = cond ^ 1;
        set_bits(branch_instr, 0, 3, cond);

        int64_t offset = 4 * 3;
        uint32_t imm19 = offset >> 2;
        set_bits(branch_instr, 5, 23, imm19);
      }

      RelocLabel *dst_label = new RelocLabel(dst_vmaddr);
      _ AppendRelocLabel(dst_label);

      {
        _ Emit(branch_instr);
        {
          _ Ldr(TMP_REG_0, dst_label);
          _ br(TMP_REG_0);
        }
      }
    } else if (inst_is_compare_b(inst)) {
      DLOG(0, "%d:relo <compare_b> at %p", relocated_insn_count++, relo_cur_src_vmaddr(ctx));

      int64_t offset = decode_imm19_offset(inst);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + offset;

      arm64_inst_t branch_instr = inst;
      {
        char op = bit(inst, 24);
        op = op ^ 1;
        set_bit(branch_instr, 24, op);

        int64_t offset = 4 * 3;
        uint32_t imm19 = offset >> 2;
        set_bits(branch_instr, 5, 23, imm19);
      }

      RelocLabel *dst_label = new RelocLabel(dst_vmaddr);
      _ AppendRelocLabel(dst_label);

      {
        _ Emit(branch_instr);
        {
          _ Ldr(TMP_REG_0, dst_label);
          _ br(TMP_REG_0);
        }
      }
    } else if (inst_is_test_b(inst)) {
      DLOG(0, "%d:relo <test_b> at %p", relocated_insn_count++, relo_cur_src_vmaddr(ctx));

      int64_t offset = decode_imm14_offset(inst);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + offset;

      arm64_inst_t branch_instr = inst;
      {
        char op = bit(inst, 24);
        op = op ^ 1;
        set_bit(branch_instr, 24, op);

        int64_t offset = 4 * 3;
        uint32_t imm14 = offset >> 2;
        set_bits(branch_instr, 5, 18, imm14);
      }

      RelocLabel *dst_label = new RelocLabel(dst_vmaddr);
      _ AppendRelocLabel(dst_label);

      {
        _ Emit(branch_instr);
        {
          _ Ldr(TMP_REG_0, dst_label);
          _ br(TMP_REG_0);
        }
      }
    } else {
      _ Emit(inst);
    }

    ctx->buffer_cursor += sizeof(arm64_inst_t);
  }
#undef _

  // update origin
  int new_origin_len = (addr_t)ctx->buffer_cursor - (addr_t)ctx->buffer;
  ctx->origin->reset(ctx->origin->addr, new_origin_len);

  // TODO: if last instr is unlink branch, ignore it
  if (branch) {
    CodeGen codegen(&turbo_assembler_);
    codegen.LiteralLdrBranch(ctx->origin->addr + ctx->origin->size);
  }

  // Bind all labels
  turbo_assembler_.RelocBind();

  // Generate executable code
  {
    auto code = AssemblyCodeBuilder::FinalizeFromTurboAssembler(&turbo_assembler_);
    ctx->relocated = code;
  }
  return 0;
}

void GenRelocateCode(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated, bool branch) {
  relo_ctx_t ctx = {0};

  ctx.buffer = ctx.buffer_cursor = (uint8_t *)buffer;
  ctx.buffer_size = origin->size;

  ctx.src_vmaddr = (vmaddr_t)origin->addr;
  ctx.dst_vmaddr = (vmaddr_t)relocated->addr;

  ctx.origin = origin;

  int ret = relo_relocate(&ctx, branch);
  if (ret != 0 || ctx.relocated == nullptr) {
    // 两种失败：relo_relocate 中途遇到无法重定位的指令（返回非 0，此时不会再
    // 走到生成代码那一步），或者 AssemblyCodeBuilder::FinalizeFromTurboAssembler
    // 在 allocateExecBlock 返回空指针时给了 nullptr（见该函数）。早前这里照样
    // 解引用 ctx.relocated，把一次可恢复的失败变成了 SIGSEGV。
    // 统一上报空区间，交给调用方的 relocated->size == 0 检查当失败处理。
    ERROR_LOG("[insn relocate] failed (ret %d); report failure", ret);
    relocated->reset(0, 0);
    return;
  }

  relocated->reset(ctx.relocated->addr, ctx.relocated->size);
}

void GenRelocateCodeAndBranch(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated) {
  GenRelocateCode(buffer, origin, relocated, true);
}

#endif
