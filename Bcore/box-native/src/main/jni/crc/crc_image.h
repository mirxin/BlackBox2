#ifndef BOX_CRC_IMAGE_H
#define BOX_CRC_IMAGE_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

// libc CRC 绕过模块的“磁盘镜像”层。
//
// 目标不是伪造 /proc/self/maps，也不是再造一份可执行的 libc 影子映射，而是：
// 进程内对自身内存的每一次读取（read(/proc/self/mem)、pread64、process_vm_readv、
// ptrace PEEK），在返回给调用方之前，把落在“只读 PT_LOAD”里的字节替换成磁盘文件
// 里的原始字节。
//
// 为什么这样是安全的：
//   - 进程内自读只有这几条系统调用入口，全部在函数级拦截，不碰 ELF、link_map、
//     DT_DEBUG、r_debug，也不改任何映射的地址与权限；
//   - 只读段（r--p / r-xp）在正常运行中与磁盘内容一致（libc 是 PIC，不需要文本
//     重定位），所以“磁盘字节”就是“未被 hook 时的内存字节”；
//   - 可写段（rw-p，含 .got/.data）运行期本来就和磁盘不同，不参与替换，
//     避免把合法的重定位结果改成错误值。
//
// 除了“内存 -> 磁盘”方向，本层还保留每个模块的标识（路径、dev/ino），
// 供 crc_snapshot 反向生成“磁盘 -> 活内存”的镜像文件：
//
//   检测方如果绕过 /proc/self/mem，改用 raw svc 直接把磁盘上的 libc.so 读出来，
//   再与自己地址空间里的内存比 CRC，上面那套“替换读到的内存”就失效了。此时
//   把“对目标模块文件的只读打开”重定向到一份“按当前内存生成的文件”，磁盘侧
//   的字节就与内存侧一致（见 crc_snapshot.cpp / crc_filehook.cpp）。
//
// 这里刻意**不保留整文件 mmap**：mmap 出来的映射会以模块路径出现在
// /proc/self/maps 里，被完整性检测当成“libc 被重复映射”的强信号。磁盘字节按需
// 用 pread64 读（见 read_image_bytes）。
namespace box::crc {

// 目标模块与区间表的上限。两张表都在 prepare_images() 里填好，之后只读：
// 热路径直接按下标访问，不加锁、不分配。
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
// 只在安装阶段调用一次；内部全部使用裸系统调用，避免被 io 模块的路径重定向
// 与本模块自身后续安装的 hook 影响。返回建立的区间数量。
size_t prepare_images();

// 已建立的区间数量；0 表示没有可替换的镜像（此时 sanitize 是空操作）。
size_t image_range_count();

// 已索引的模块数量。
size_t image_module_count();

// 按下标取模块；越界返回 nullptr。模块表在 prepare_images() 之后只读。
const ImageModule *image_module_at(size_t index);

// 取区间表（按 begin 升序）。count 可空；未建立时返回 nullptr。
const ImageRange *image_ranges(size_t *count);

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
bool touches_image(uintptr_t address, size_t length);

// 把 [address, address+length) 这段“刚读出来的进程内存”改写为磁盘镜像内容。
// 不在任何只读镜像区间内的字节保持原样。要求 prepare_images() 已返回且期间无并发写。
void sanitize_memory(uintptr_t address, void *buffer, size_t length);

}  // namespace box::crc

#endif  // BOX_CRC_IMAGE_H
