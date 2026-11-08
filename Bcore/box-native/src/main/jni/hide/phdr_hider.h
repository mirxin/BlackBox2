#ifndef BOX_HIDE_PHDR_HIDER_H
#define BOX_HIDE_PHDR_HIDER_H

namespace box::hide {

// dl_iterate_phdr 过滤。
//
// hide 模块原本只处理 /proc/self/maps（map_hider）与自身库的映射替换；但检测方
// 往往直接调用 dl_iterate_phdr 枚举模块，用“是否出现非 /system 路径”来判断
// 进程被注入。这里 hook dl_iterate_phdr，对“外部枚举者”隐藏/伪装框架自己的库。
//
// 两个约束：
//   1. 只过滤“外部调用者”的枚举。框架自己的扫描（syscall 模块的访客 so 定位、
//      lsplant 的 linker 定位）必须看到完整列表，否则会反过来把自己藏掉；
//      判断方式是对回调函数做 dladdr，拿到它所在的模块/目录与本库比较。
//   2. 处理方式分两种：
//      - 检测方自己的模块（basename 为 libvat_native.so）整条跳过：它靠
//        dl_iterate_phdr 找到自己并做代码 CRC 基线，藏掉后基线采样数为 0；
//      - 其余框架模块（宿主 APK 的 nativeLibraryDir、/virtual/cache、
//        /virtual/system、/files/.shim，以及按 basename 认出的 libvmcore /
//        libvmpreload / libdobby / liblsplant / liblzma）只把 dlpi_name 换成
//        /apex 下的系统路径，dlpi_addr / dlpi_phdr 原样保留，unwinder 不受影响。
//
// own_directory 由调用方用 dladdr 解析本库得到（以 '/' 结尾），可为空串。
int install_phdr_hider(const char *own_directory);

bool phdr_hider_installed();

// 运行期追加的伪装判定。matcher 收到模块的绝对路径，返回 true 表示这个模块也要
// 按“系统库”伪装（dlpi_name 换成 /apex 下的同名路径，dlpi_addr / dlpi_phdr 不动）。
//
// 给 link 模块用：服务进程可以随时推送一批“需要隐藏的 so”，那些库不是编译期常量，
// 但 hide 模块已经装好了 dl_iterate_phdr 过滤，再挂一个判定即可，无需重复 hook。
// matcher 在 dl_iterate_phdr 热路径上被调用，必须无锁、不可阻塞。
using ExtraDisguiseMatcher = bool (*)(const char *path);
void set_extra_disguise_matcher(ExtraDisguiseMatcher matcher);

}  // namespace box::hide

#endif  // BOX_HIDE_PHDR_HIDER_H
