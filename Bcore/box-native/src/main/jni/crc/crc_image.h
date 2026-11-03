#ifndef BOX_CRC_IMAGE_H
#define BOX_CRC_IMAGE_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

// libc CRC 绕过模块的“磁盘镜像”层。
//
// 目标不是伪造 /proc/self/maps，也不是再造一份可执行的 libc 影子映射。索引本身
// 是双向的，两个方向共用同一张 PT_LOAD 表（begin / end / file_offset / file_size），
// 但**现在的策略只依赖磁盘侧**：
//
//   磁盘 -> 内存（主路径）：把对目标模块文件的只读打开重定向到一份“内容等于活
//     内存”的镜像文件，让检测方读磁盘时读到的是当前内存的字节。见
//     crc_snapshot.cpp / crc_filehook.cpp。
//
//   内存 -> 磁盘（仅当镜像容器建不起来时）：拦截进程内自读（/proc/self/mem、
//     pread64、process_vm_readv、ptrace PEEK），把落在只读 PT_LOAD 里的字节换成
//     磁盘文件里的原始字节。见 sanitize_memory。
//
// 为什么主路径彻底倒向磁盘侧：检测方可以直接解引用自己地址空间里的
// region.start（libvat_native 的 crc32Of 就是这么做的），那条通道绕不过去，
// 所以“内存里有什么”只能承认。既然如此，任何把内存读数换成磁盘字节的做法都会
// 制造出“内存 ≠ 磁盘”这个结论——它只需要分别走两条通道各读一次就能发现。
// 只有在磁盘侧实在伪装不了（memfd 与临时文件都失败）时，才退回旧的单侧策略。
//
// 为什么这样是安全的：
//   - 不碰 ELF、link_map、DT_DEBUG、r_debug，也不改任何映射的地址与权限；
//   - 镜像按文件偏移逐段覆盖，读到的每段字节都与检测方自己要读的那段一致；
//   - 可写段（rw-p，含 .got/.data）运行期本来就和磁盘不同，不属于“被改写”的
//     判据，但镜像里仍用活内存覆盖——检测方从镜像读 GOT 时看到的是重定位后的值。
//
// 这里刻意**不保留整文件 mmap**：mmap 出来的映射会以模块路径出现在
// /proc/self/maps 里，被完整性检测当成“libc 被重复映射”的强信号。磁盘字节按需
// 用 pread64 读（见 read_image_bytes）。
namespace box::crc {

// 目标模块与区间表的上限。表在 prepare_images() 里建好，之后可以运行期追加
// （add_image_module），所以读者看到的是“某个时刻的完整快照”——热路径用读者护栏
// 取表，不分配、不长时间持锁。
constexpr size_t kMaxImageModules = 64;
constexpr size_t kMaxImageRanges = 768;

// 一个 PT_LOAD 段。
struct ImageRange {
    uintptr_t begin = 0;        // 运行期虚拟地址
    uintptr_t end = 0;          // begin + p_memsz
    uintptr_t file_offset = 0;  // 该段在文件中的偏移（p_offset）
    size_t file_size = 0;       // 该段在文件中实际存在的字节数（p_filesz）
    size_t module = 0;          // 所属模块下标（g_modules）
    // 可写段（含 .got/.data/RELRO）：sanitize_memory 不碰它（重定位结果本来就
    // 和磁盘不同），但生成“磁盘 -> 活内存”镜像时要把它覆盖成活内存，否则检测方
    // 从文件里读到的 GOT 会是没有重定位的旧值。
    bool writable = false;
};

// 一个被索引的目标模块。
struct ImageModule {
    char name[96] = {};         // basename，用于快速预筛
    char path[PATH_MAX] = {};   // dlpi_name 里的真实路径
    uintptr_t base = 0;         // load bias（ELF 头所在地址）
    // 刻意不保存常开 fd：检测方会遍历 /proc/self/fd，只要有一个“大小等于 libc、
    // 且以 ELF 头开头”的常开 fd，就会判成“libc 活内存镜像”。磁盘字节按需
    // open/read/close（见 read_image_bytes）。
    size_t file_size = 0;       // 文件字节数
    uint64_t dev = 0;           // 文件所在的设备号
    uint64_t ino = 0;           // 文件的 inode
};

// 解析所有目标模块（BOX_CRC_MODULES，默认 libc.so,libart.so）的磁盘文件，
// 为其中每个 PT_LOAD 建立 虚拟地址 -> 文件偏移 的索引。
//
// 安装阶段调用一次；内部全部使用裸系统调用，避免被 io 模块的路径重定向
// 与本模块自身后续安装的 hook 影响。返回建立的区间数量。
size_t prepare_images();

// 运行期把一个模块追加进索引，返回其下标（已存在则返回原下标，SIZE_MAX 表示
// 无法加入）。
//
// 为什么需要它：crc_svcbridge 会往应用 so 的可执行段里写 Dobby 补丁，那些字节
// 与磁盘不一致。检测方只要把“自己的 so 磁盘内容”和“同一段活内存”比一次 CRC
// 就能发现（它用 crc32Of(region.start) 直接解引用，没有任何 syscall 可拦）。
// 所以每插桩一个 so，就把它注册进来，让它也有一份“内容等于活内存”的镜像，
// 磁盘侧读到的字节随内存一起变，比对自然一致。
//
// 追加是增量且线程安全的：区间表用多缓冲轮换发布，热路径（sanitize/touches）不加锁。
// 调用点位于巡检线程，内部只用裸 syscall 与 maps 解析，不碰 linker 锁。
size_t add_image_module(const char *path);

// 索引表版本号：每次区间表内容变化（初次建立 / 追加模块）都会 +1。
// 依赖区间表做长期缓存的调用方（crc_snapshot 的写入计划）据此判断缓存是否过期。
size_t image_generation();

// 已建立的区间数量；0 表示没有可替换的镜像（此时 sanitize 是空操作）。
size_t image_range_count();

// 已索引的模块数量。
size_t image_module_count();

// 按下标取模块；越界返回 nullptr。
//
// 注意：返回的是**活动表内部的指针**。表是轮换发布的（add_image_module 会在
// 运行期整体替换它），所以这个指针只在当前调用栈内有效，不能存起来跨调用用。
// 需要把路径交给内核（比如视图过滤器替换 readlink 结果、stat 真实模块）时，
// 用下面的 copy_image_module_path()。
const ImageModule *image_module_at(size_t index);

// 把第 index 个模块的路径拷进 out（保证 NUL 结尾，容量不足返回 false）。
//
// 与 image_module_at() 的区别是内部持有读者护栏：拷贝期间表不会被发布覆盖，
// 拷贝完就与表脱钩。凡是**要交给内核**、或要跨一次发布继续用的路径都必须用它
// （视图过滤器就是先拷进线程局部缓冲再返回）。
bool copy_image_module_path(size_t index, char *out, size_t capacity);

// 把第 index 个模块的描述整体拷进 *out（同样持读者护栏）。
//
// crc_snapshot 的填镜像流程会连续用 file_size 好几轮（ftruncate、分块拷贝、
// 尾部裁剪），中途若插进一次发布，模块表就换了内容——拷贝一份再干活最省心。
bool copy_image_module(size_t index, ImageModule *out);

// 是否存在一个模块，其文件大小 + slack 正好等于 size。
//
// 整个循环在一次读者护栏内完成，用一个布尔返回值代替「逐个取指针再读字段」：
// 后者在两次调用之间可能遇到一次发布，读到的是新旧混合的视图。这是 fstat 的
// 第一级判据，调用频率极高，不能在这里拷 300 字节的结构体。
bool image_module_size_matches(uint64_t size, uint64_t slack);

// basename 是否等于某个已索引模块的名字（同样在一次护栏内扫完）。
bool image_module_name_matches(const char *basename);

// 取区间表（按 begin 升序）。count 可空；未建立时返回 nullptr。
//
// 注意：返回的是活动表的内部指针，内容会被运行期追加模块后的发布替换。只适合
// **即取即用**的短读（遍历一遍就丢）。要在两次调用之间保持稳定，调用方必须先
// 取 image_generation()，用完后重新比对；不一致就重做一遍。
const ImageRange *image_ranges(size_t *count);

// 把区间表整个拷进 out（out 可为空，此时只查询条目数），返回拷贝的条目数。
//
// crc_snapshot 的 fill_image_locked 会按区间表逐段 pwrite，中间可能被
// add_image_module 的发布打断（那边持 g_table_mutex，与 g_slot_mutex 互不相干），
// 所以那张表必须先拷出来再用。
size_t copy_image_ranges(ImageRange *out, size_t capacity);

// 一次打开、多次读取。大批量搬运（生成镜像文件要整份拷贝模块）时用它，
// 避免每读一个分块就 open/pread/close 一轮：libart.so 这种几十 MB 的模块
// 按 16KB 分块就是上千次 open/close，系统调用开销比拷贝本身还大。
//
// 仍然不保留常开 fd：对象生命周期由调用方控制，析构即 close。
class ImageReader {
public:
    ImageReader() = default;
    ~ImageReader();

    ImageReader(const ImageReader &) = delete;
    ImageReader &operator=(const ImageReader &) = delete;

    // 打开第 index 个模块的磁盘文件；失败返回 false（对象保持关闭状态）。
    bool open(size_t module_index);
    // 读取 [offset, offset+length)；失败返回 false。
    bool read(uint64_t offset, void *buffer, size_t length);
    void close();
    bool is_open() const;
    // 底层 fd（-1 表示未打开）。给 copy_file_range 这类“整份拷贝”的快速路径用；
    // 调用方不得关闭它，也不要让它活到 ImageReader 析构之后。
    int native_fd() const;

private:
    int fd_ = -1;
};

// 从第 index 个模块的磁盘文件读取 [offset, offset+length) 到 buffer。
// 失败返回 false（buffer 内容未定义）。热路径上不分配、不加锁。
bool read_image_bytes(size_t module_index, uint64_t offset, void *buffer, size_t length);

// 按路径查找模块，自动忽略 maps 路径末尾的 " (deleted)"。
// 返回模块下标；SIZE_MAX 表示不是目标模块。
size_t find_image_module(const char *path);

// 按 (dev, ino) 查找模块：/system/lib64/libc.so 与 /apex/.../libc.so 这类
// 同一文件的不同路径写法（符号链接、bind mount）用路径字符串匹配不到。
size_t find_image_module_by_identity(uint64_t dev, uint64_t ino);

// [address, address+length) 是否与任一“不可写”镜像区间相交。
//
// 读热路径上先用它做一次廉价预判（二分查找，不分配、不加锁、不发系统调用），
// 只有命中时才有必要去确认“这个 fd 到底是不是 /proc/<pid>/mem”。
//
// 镜像容器已经就绪的模块不计入（见 sanitize_memory 的说明）：那些模块的内存
// 侧本来就不再改写，报 true 只会让 crc_memread 白发一次 readlinkat。
bool touches_image(uintptr_t address, size_t length);

// 把 [address, address+length) 这段“刚读出来的进程内存”改写为磁盘镜像内容。
// 不在任何只读镜像区间内的字节保持原样。
//
// 只对**镜像容器没建起来**的模块生效。容器就绪的模块保持原样，理由见函数实现里
// 的长注释：检测方可以直接解引用自己的地址空间，内存侧的事实只能是活内存；此
// 时把 /proc/self/mem 的读数换成磁盘字节，等于主动制造“内存与磁盘不一致”。
void sanitize_memory(uintptr_t address, void *buffer, size_t length);

}  // namespace box::crc

#endif  // BOX_CRC_IMAGE_H
