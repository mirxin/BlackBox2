#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "io_hook.h"
#include "log.h"
#include "redirect.h"

// 访客原生进程的重定向入口。
//
// 背景：Dobby 的 inline hook 只作用于“安装 hook 的那个进程镜像”。宿主
// (libvmcore.so) exec 出 guest 的 bash 之后，那是一个全新的进程镜像，宿主的 hook
// 全部消失。于是 bash 自己 stat("/data/data/com.termux/files/usr/bin/id") 会失败，
// 报 "command not found"（exit 127）。
//
// 因此把同一套 io hook 编译进本库 (libboxio.so)，由宿主的 exec hook 通过
// LD_PRELOAD 注入到每个访客进程；本构造函数在 main() 之前读取环境里的重定向配置
// 并安装 hook，后续所有访客进程再依次继承 LD_PRELOAD，形成链式覆盖。
//
// 宿主进程不会 LD_PRELOAD 本库，所以这里用 BOX_IO_GUEST 显式开关，避免误装。
extern "C" __attribute__((constructor)) void boxio_guest_preload_init() {
    const char *enabled = getenv("BOX_IO_GUEST");
    if (enabled == nullptr || strcmp(enabled, "1") != 0) {
        return;
    }

    const char *internal = getenv("BOX_IO_INTERNAL_PREFIX");
    const char *external = getenv("BOX_IO_EXTERNAL_PREFIX");
    const char *user_id = getenv("BOX_IO_USER_ID");
    if (internal != nullptr) {
        box::io::set_internal_directory_prefix(internal);
    }
    if (external != nullptr) {
        box::io::set_external_directory_prefix(external);
    }
    if (user_id != nullptr) {
        box::io::set_redirect_user_id(atoi(user_id));
    }

    LOGI("boxio guest preload: installing path hooks in pid %d (uid=%s)",
         getpid(), user_id != nullptr ? user_id : "?");
    box::io::init_file_redirect_hooks();
}
