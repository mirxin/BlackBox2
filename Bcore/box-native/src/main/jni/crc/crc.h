#ifndef BOX_CRC_H
#define BOX_CRC_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>

// libc CRC 绕过模块。
//
// 检测方比对“磁盘上的 libc.so”与“自己地址空间里的 libc 字节”，两条通道必须讲
// 同一个故事。索引是双向的，两个方向共用同一张 PT_LOAD 表（begin / end /
// file_offset / file_size），但策略只依赖磁盘侧：
//
//   磁盘 -> 内存（主路径）：把对目标模块文件的只读打开重定向到一份“内容等于活
//     内存”的镜像文件。
//   内存 -> 磁盘（仅当镜像容器建不起来时）：拦截进程内自读（/proc/self/mem、
//     pread64、process_vm_readv、ptrace PEEK），把落在只读 PT_LOAD 里的字节换成
//     磁盘文件里的原始字节。
//
// 为什么主路径倒向磁盘侧：检测方可以直接解引用自己地址空间里的 region.start
// （它的 CRC 自检就是这么做的），那条通道绕不过去，所以“内存里有什么”只能承认。
// 既然如此，任何把内存读数换成磁盘字节的做法都会制造出“内存 ≠ 磁盘”，检测方各
// 读一次就能发现。只有磁盘侧实在伪装不了（memfd 与临时文件都失败）时才退回旧的
// 单侧策略。
//
// 刻意不保留整文件 mmap：mmap 出来的映射会以模块路径出现在 /proc/self/maps 里，
// 被完整性检测当成“libc 被重复映射”的强信号。也刻意不保留常开 fd：检测方会遍历
// /proc/self/fd，一个“大小等于 libc、且以 ELF 头开头”的常开 fd 就会暴露镜像。
// 磁盘字节一律按需 pread64。
namespace box {
class Crc {
public:
    // 表在 prepare_images() 里建好，之后可运行期追加（add_image_module）。
    // 读者拿到的是“某个时刻的完整快照”，热路径不分配、不长时间持锁。
    static constexpr size_t kMaxImageModules = 64;
    static constexpr size_t kMaxImageRanges = 768;

    // 一个 PT_LOAD 段。
    struct ImageRange {
        uintptr_t begin;        // 运行期虚拟地址
        uintptr_t end;          // begin + p_memsz
        uintptr_t file_offset;  // 该段在文件中的偏移（p_offset）
        size_t file_size;       // 文件中实际存在的字节数（p_filesz）
        size_t module;          // 所属模块下标
        // 可写段（含 .got/.data/RELRO）：sanitize_memory 不碰它（重定位结果本来
        // 就和磁盘不同），但生成“磁盘 -> 活内存”镜像时必须把它覆盖成活内存，
        // 否则检测方从文件里读到的 GOT 会是没有重定位的旧值。
        bool writable;
    };

    // 一个被索引的目标模块。
    struct ImageModule {
        char name[96];          // basename，用于快速预筛
        char path[PATH_MAX];    // dlpi_name 里的真实路径
        uintptr_t base;         // load bias（ELF 头所在地址）
        size_t file_size;       // 文件字节数
        uint64_t dev;           // 文件所在的设备号
        uint64_t ino;           // 文件的 inode
    };

    // 一次打开、多次读取：整份搬运模块时避免每读一个分块就 open/pread/close
    // 一轮（libart 几十 MB 按 16KB 分块就是上千次系统调用，开销比拷贝本身还大）。
    // 仍然不保留常开 fd，对象析构即 close。
    class ImageReader {
    public:
        ImageReader() = default;
        ~ImageReader();
        ImageReader(const ImageReader &) = delete;
        ImageReader &operator=(const ImageReader &) = delete;

        bool open(size_t module_index);
        bool read(uint64_t offset, void *buffer, size_t length);
        void close();
        bool is_open() const;
        // 底层 fd（-1 表示未打开）。给 copy_file_range 这类整份拷贝的快速路径用；
        // 调用方不得关闭它，也不要让它活到对象析构之后。
        int native_fd() const;

    private:
        int fd_ = -1;
    };

    // 解析所有目标模块（BOX_CRC_MODULES，默认 libc.so,libart.so）的磁盘文件，为
    // 其中每个 PT_LOAD 建立 虚拟地址 -> 文件偏移 的索引。安装阶段调用一次；内部
    // 全部使用裸系统调用，避免被 io 模块的路径重定向与自身后续的 hook 影响。
    static size_t prepare_images();

    // 运行期追加一个模块，返回下标（已存在返回原下标，SIZE_MAX 表示无法加入）。
    //
    // 为什么需要：svcbridge 会往应用 so 的可执行段里写 Dobby 补丁，那些字节与磁盘
    // 不一致，而检测方用 crc32Of(region.start) 直接解引用就能发现。所以每插桩一个
    // so 就把它注册进来，让它也有“内容等于活内存”的镜像。调用点在巡检线程，内部
    // 只用裸 syscall 与 maps 解析，不碰 linker 锁。
    static size_t add_image_module(const char *path);

    // 区间表版本号：每次内容变化（初次建立 / 追加模块）+1。依赖它做长期缓存的
    // 调用方（snapshot 的写入计划）据此判断缓存过期。
    static size_t image_generation();

    static size_t image_range_count();
    static size_t image_module_count();

    // 返回的是活动表内部的指针。表是轮换发布的，这个指针只在当前调用栈内有效。
    // 要交给内核或跨一次发布继续用的路径必须用 copy_image_module_path()。
    static const ImageModule *image_module_at(size_t index);
    static bool copy_image_module_path(size_t index, char *out, size_t capacity);

    // 填镜像时要连续用 file_size 好几轮（ftruncate、分块拷贝、尾部裁剪），中途若
    // 插进一次发布，模块表就换了内容——拷贝一份再干活最省心。
    static bool copy_image_module(size_t index, ImageModule *out);

    // 整个循环在一次读者护栏内完成，用一个布尔返回值代替“逐个取指针再读字段”：
    // 后者在两次调用之间可能遇到一次发布，读到新旧混合的视图。这是 fstat 的第一
    // 级判据，调用频率极高，不能在这里拷 300 字节的结构体。
    static bool image_module_size_matches(uint64_t size, uint64_t slack);
    static bool image_module_name_matches(const char *basename);

    // 区间表按 begin 升序。返回活动表的内部指针，只适合即取即用的短读；要在两次
    // 调用之间保持稳定，调用方先取 image_generation()，用完重新比对。
    static const ImageRange *image_ranges(size_t *count);
    // 拷一份再用：fill_image_locked 逐段 pwrite 期间可能被 add_image_module 的
    // 发布打断。
    static size_t copy_image_ranges(ImageRange *out, size_t capacity);

    static bool read_image_bytes(size_t module_index, uint64_t offset, void *buffer, size_t length);

    // 按路径查找模块，自动忽略 maps 路径末尾的 " (deleted)"。SIZE_MAX 表示不是
    // 目标模块。
    static size_t find_image_module(const char *path);

    // 按 (dev, ino) 查找：/system/lib64/libc.so 与 /apex/.../libc.so 这类同一文件的
    // 不同路径写法（符号链接、bind mount）用路径字符串匹配不到。
    static size_t find_image_module_by_identity(uint64_t dev, uint64_t ino);

    // [address, address+length) 是否与任一不可写镜像区间相交。读热路径上先用它做
    // 廉价预判（二分查找，不分配、不加锁、不发系统调用），命中才有必要去确认
    // “这个 fd 到底是不是 /proc/<pid>/mem”。容器已就绪的模块不计入：那些模块的
    // 内存侧本来就不再改写。
    static bool touches_image(uintptr_t address, size_t length);

    // 把这段“刚读出来的进程内存”改写为磁盘镜像内容，区间外的字节保持原样。
    // 只对镜像容器没建起来的模块生效（理由见上方主路径说明：此时改成磁盘字节
    // 等于主动制造“内存与磁盘不一致”）。
    static void sanitize_memory(uintptr_t address, void *buffer, size_t length);

    // 镜像容器比真实模块文件多出的字节数：容器大小 = 模块真实大小 + 松量。
    //
    // 松量的用途不只是“别让大小正好相等”，也让外部（fd 视图过滤器、svc gate）用
    // 一次整数比较就否掉绝大多数 fd：只有大小恰好等于“某模块大小 + 松量”的 fd 才
    // 值得进一步 readlink 确认。两边必须用同一个常量，否则初筛会永远不命中。
    static constexpr size_t kImageSlackBytes = 4096;

    // 为第 module_index 个模块生成/刷新镜像文件，返回一个稳定路径：同一模块在整个
    // 进程生命周期内返回同一个指针与同一段字符串，可以直接交给任意线程打开。
    //
    // 内容按当前内存重建，以包含装得比 crc 更晚的 hook 补丁；重建失败时保留上一份
    // 内容（返回依然有效）。返回 nullptr 表示该模块无法建立镜像。
    //
    // 重建有节流：同一模块在一个时间窗内只重建一次。检测方常在循环里连续 open 同一
    // 模块几十次，每次都整份重写会让命中路径退化成一串全量拷贝；而“之后又装了新
    // hook”是毫秒级偶然事件。窗口内的调用直接拿上次的路径，且不取全局锁。
    static const char *refresh_image_file(size_t module_index);

    // 预创建所有模块的镜像容器（固定 fd / 固定路径 + 文件大小），不填内容：第一次
    // 真正命中时才按当时内存生成，避免为没人读的模块白复制几十 MB。
    static size_t prepare_image_files();

    static size_t ready_image_file_count();

    // 只表示容器建好了，不代表内容填过。这个判据决定内存侧要不要伪装：两个方向的
    // 伪装必须讲同一个故事，否则检测方各读一次再比对就能发现矛盾。
    static bool image_container_active(size_t module_index);

    // 运行期追加的模块（svcbridge 插桩过的应用 so）必须走这一步：容器一旦就绪，
    // 这个模块的磁盘读取就一定被导向镜像，内存侧也就不再伪装；容器还没就绪时内存
    // 侧仍在伪装，两边讲的不是同一个故事。所以在登记进索引之后、检测方可能来读
    // 之前，先把容器落实。
    static bool ensure_image_container(size_t module_index);

    // 把 /proc/self/fd/N 反查到的路径映射回模块下标。镜像文件名里编码了模块下标
    // （.art_cache_<pid>_<idx>.bin），所以调用方即使完全绕过 gate（自己内联 svc、
    // fd 也没被跟踪），也能凭路径认出“这是我生成的镜像”，给出与真实模块一致的
    // stat。返回 SIZE_MAX 表示不是镜像文件。
    static size_t module_index_for_image_path(const char *path);

    // 判断一次只读打开是否命中目标模块；SIZE_MAX 表示不命中。
    //
    // dirfd 参与判定：`openat(dirfd, "libc.so", O_RDONLY)` 这类相对路径会先按
    // /proc/self/fd/<dirfd> 反查出目录再拼成绝对路径；AT_FDCWD 的相对路径受进程
    // cwd 影响、意义不大，直接不命中。
    static size_t find_redirect_module(int dirfd, const char *path, int flags);

    // “目标模块文件 -> 活内存镜像”的重定向。需要 prepare_images() 已完成。幂等。
    // 只处理只读打开，不碰任何写入/创建/截断语义；/proc 下的路径完全不参与
    // （maps、map_files 的读取必须保持真实）。
    static void install_file_hooks();
    static bool file_hooks_installed();

    // 匿名 svc 跳板桥。
    //
    // 检测方可以完全不经过应用 so 里的 svc 站点：自己 mmap 一页匿名内存，写入
    //   orr x8, xzr, x6 ; svc #0 ; ret
    // 再 mprotect 成 r-x，通过函数指针调用这页，任何 so 文本段插桩都看不到它的
    // openat/openat2/newfstatat。
    //
    // 唯一还能观察到它的时机是它把跳板页从 rw 改成 r-x 的那次 mprotect：回调里确认
    // 页首 12 字节正是上面三条指令，就把页首改写成
    //     ldr x16, #8 ; br x16 ; <gate 地址>
    // 于是之后每一次“raw svc”都会先进入 crc_syscall_gate。gate 里做两件事：
    //   1. openat2/openat：目标是模块的只读打开时把路径换成镜像；
    //   2. newfstatat(AT_EMPTY_PATH)/fstat：对镜像 fd 返回真实模块文件的 stat，使
    //      “fd 身份 == 路径身份 == maps inode”的自洽校验通过。
    // 同一套处理也注册成 svc 观察者，覆盖检测方走“自己的内联 svc”的情况。
    //
    // 观察者只在 mprotect / svc 站点确实被插桩时才生效，所以还起了一个自带巡检线程
    // （install 时启动，见 stub_watchdog_main）：
    //   - sweep_anonymous_stubs()：直接枚举 maps 的匿名可执行小映射，按 12 字节特征
    //     找出跳板页并改写，不依赖任何插桩时序；
    //   - instrument_probe_modules()：自己扫应用 so 的可执行段，把 openat/openat2/
    //     newfstatat/fstat/statx 站点装上自己的处理函数，不依赖 syscall 模块的加载
    //     监听是否命中了这个 so。
    // 安装失败不影响原有逻辑，只是退回“不处理匿名跳板”的行为。
    static bool install_svc_bridge();
    static bool svc_bridge_installed();

    // “fd 身份”修正：让镜像 fd 看起来就是它被重定向之前的那个模块文件。
    //
    // 检测方不需要读内容就能拆穿重定向：
    //   fstat(fd).st_size = 模块大小 + kImageSlackBytes（不是 libc 的真实大小）
    //   fstat(fd).st_ino  = 镜像的 inode（与模块文件完全不同）
    //   readlink("/proc/self/fd/N") = ".../.art_cache_<pid>_<idx>.bin"
    // 任意一条成立，“这个 fd 不是它自称的文件”就成立了，字节伪装得再干净也没用。
    // 所以对三个方向做反向修正：fstat/fstatat(AT_EMPTY_PATH) 与 statx 归还真实模块
    // stat，readlink/readlinkat 归还真实模块路径。
    //
    // 判定 fd 是不是镜像走“先廉价后昂贵”两级：先比 st_size 是否等于某个模块的容器
    // 大小（O(模块数) 的整数比较，不发系统调用），命中才 readlinkat 反查确认。fstat
    // 是进程里最高频的调用之一，不能每次都为它发一次系统调用。
    static void install_view_filters();
    static bool view_filters_installed();

    // 给第 module_index 个模块做一次“fd 身份”修正：把 *info 替换成真实模块文件的
    // stat，返回 true 表示确实改写了。供 raw svc gate 复用（那条路径上 fstat 已被
    // 改写成 newfstatat(真实路径)，但 gate 的兜底分支需要一个不依赖 fd 的入口）。
    static bool stat_from_module(size_t module_index, struct stat *info);

    // 把一个“可能是镜像路径”的字符串还原成真实模块路径；nullptr 表示它不是镜像
    // 路径。返回的指针指向线程局部缓冲，下次在同一线程上调用就会被覆盖，调用方拿到
    // 后要立刻用掉（现有调用点都是直接下发内核）。
    static const char *image_view_path(const char *path);

    // 安装“进程内自读”相关 hook：
    //   - /proc/self/mem 的 read（通过 hide 的 read sink，未装 hide 时自己 hook）
    //   - pread64 / pread / preadv / preadv64 / readv
    //   - process_vm_readv（仅 pid == self）
    //   - ptrace（仅 PTRACE_PEEKDATA / PTRACE_PEEKTEXT 且 pid == self）
    // 要求 prepare_images() 已经建立好索引；否则什么都不做。
    static void install_memory_hooks();
    static bool memory_hooks_installed();

    // preload 入口。优先级排在 hide / io / syscall 之后：hide 必须先装好 read hook，
    // crc 才能挂 read sink；io 的路径重定向必须已经生效，crc 用裸系统调用绕过它，
    // 顺序本身不影响结果。
    static void preload_init();
};
}  // namespace box

#endif  // BOX_CRC_H
