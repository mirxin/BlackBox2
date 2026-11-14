#ifndef BOX_IO_IO_HOOK_H
#define BOX_IO_IO_HOOK_H

namespace box::io {

void init_file_redirect_hooks();

// preload 入口。重定向配置由 link 先行写入快照，这里不读环境变量。
void preload_init();

}  // namespace box::io

#endif  // BOX_IO_IO_HOOK_H
