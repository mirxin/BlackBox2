#include "exec_util.h"

#include <elf.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <cstdint>

#include "syscall_util.h"

// 全部使用 sys_* / pread 等不经过本模块 hook 的入口，避免在 execve hook 内部
// 再次触发 open/stat 重定向（也避免 trampoline 尚未发布时的递归）。
namespace box::io {
namespace {

bool pread_full(int fd, void *buffer, size_t count, off_t offset) {
    char *cursor = static_cast<char *>(buffer);
    while (count > 0) {
        const ssize_t n = pread(fd, cursor, count, offset);
        if (n <= 0) {
            return false;
        }
        cursor += n;
        offset += n;
        count -= static_cast<size_t>(n);
    }
    return true;
}

// 把虚拟地址转换成文件偏移：遍历 PT_LOAD，找到包含该地址的段。
bool vaddr_to_offset(const std::vector<Elf64_Phdr> &loads, uint64_t vaddr,
                     uint64_t &offset) {
    for (const Elf64_Phdr &phdr : loads) {
        if (vaddr >= phdr.p_vaddr && vaddr < phdr.p_vaddr + phdr.p_filesz) {
            offset = phdr.p_offset + (vaddr - phdr.p_vaddr);
            return true;
        }
    }
    return false;
}

std::string read_cstring(int fd, uint64_t offset, size_t max_length) {
    std::string value;
    value.reserve(256);
    char chunk[256];
    uint64_t cursor = offset;
    while (value.size() < max_length) {
        const ssize_t n = pread(fd, chunk, sizeof(chunk), cursor);
        if (n <= 0) {
            break;
        }
        for (ssize_t i = 0; i < n; ++i) {
            if (chunk[i] == '\0') {
                return value;
            }
            value.push_back(chunk[i]);
            if (value.size() >= max_length) {
                return value;
            }
        }
        cursor += static_cast<uint64_t>(n);
    }
    return value;
}

void split_on_colon(const std::string &value, std::vector<std::string> &out) {
    size_t start = 0;
    while (start <= value.size()) {
        const size_t end = value.find(':', start);
        const std::string item = (end == std::string::npos)
                                     ? value.substr(start)
                                     : value.substr(start, end - start);
        if (!item.empty()) {
            out.push_back(item);
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
}

}  // namespace

ExecFileKind classify_exec_file(const char *path, std::string &interpreter,
                                std::string &argument) {
    interpreter.clear();
    argument.clear();
    if (path == nullptr) {
        return ExecFileKind::kOther;
    }

    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return ExecFileKind::kOther;
    }

    unsigned char buffer[256];
    const ssize_t n = read(fd, buffer, sizeof(buffer) - 1);
    close(fd);
    if (n < 4) {
        return ExecFileKind::kOther;
    }
    buffer[n] = '\0';

    if (buffer[0] == 0x7f && buffer[1] == 'E' && buffer[2] == 'L' &&
        buffer[3] == 'F') {
        return ExecFileKind::kElf;
    }

    if (buffer[0] != '#' || buffer[1] != '!') {
        return ExecFileKind::kOther;
    }

    const char *cursor = reinterpret_cast<const char *>(buffer) + 2;
    while (*cursor == ' ' || *cursor == '\t') {
        ++cursor;
    }

    const char *start = cursor;
    while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t' &&
           *cursor != '\n' && *cursor != '\r') {
        ++cursor;
    }
    if (cursor == start) {
        return ExecFileKind::kOther;
    }
    interpreter.assign(start, static_cast<size_t>(cursor - start));

    // shebang 只允许一个可选参数（内核语义），读到行尾。
    while (*cursor == ' ' || *cursor == '\t') {
        ++cursor;
    }
    start = cursor;
    while (*cursor != '\0' && *cursor != '\n' && *cursor != '\r') {
        ++cursor;
    }
    if (cursor > start) {
        argument.assign(start, static_cast<size_t>(cursor - start));
    }
    return ExecFileKind::kScript;
}

bool is_elf_file(const char *path) {
    std::string interpreter;
    std::string argument;
    return classify_exec_file(path, interpreter, argument) == ExecFileKind::kElf;
}

bool read_elf_runpath(const char *path, std::vector<std::string> &runpaths) {
    runpaths.clear();
    if (path == nullptr) {
        return false;
    }

    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }

    bool result = false;
    Elf64_Ehdr header;
    if (pread_full(fd, &header, sizeof(header), 0) &&
        header.e_ident[EI_MAG0] == ELFMAG0 &&
        header.e_ident[EI_MAG1] == ELFMAG1 &&
        header.e_ident[EI_MAG2] == ELFMAG2 &&
        header.e_ident[EI_MAG3] == ELFMAG3 &&
        header.e_ident[EI_CLASS] == ELFCLASS64 &&
        header.e_ident[EI_DATA] == ELFDATA2LSB &&
        header.e_phoff != 0 && header.e_phnum > 0 &&
        header.e_phentsize == sizeof(Elf64_Phdr)) {
        std::vector<Elf64_Phdr> loads;
        uint64_t dynamic_offset = 0;
        uint64_t dynamic_size = 0;

        for (unsigned int i = 0; i < header.e_phnum; ++i) {
            Elf64_Phdr phdr;
            const uint64_t at =
                header.e_phoff + static_cast<uint64_t>(i) * header.e_phentsize;
            if (!pread_full(fd, &phdr, sizeof(phdr), at)) {
                break;
            }
            if (phdr.p_type == PT_LOAD) {
                loads.push_back(phdr);
            } else if (phdr.p_type == PT_DYNAMIC) {
                dynamic_offset = phdr.p_offset;
                dynamic_size = phdr.p_filesz;
            }
        }

        if (dynamic_offset != 0 && dynamic_size >= sizeof(Elf64_Dyn)) {
            const size_t count = static_cast<size_t>(dynamic_size / sizeof(Elf64_Dyn));
            std::vector<Elf64_Dyn> dynamic(count);
            if (pread_full(fd, dynamic.data(), count * sizeof(Elf64_Dyn),
                           dynamic_offset)) {
                uint64_t string_table = 0;
                uint64_t runpath_offset = 0;
                uint64_t rpath_offset = 0;
                for (const Elf64_Dyn &entry : dynamic) {
                    if (entry.d_tag == DT_STRTAB) {
                        string_table = entry.d_un.d_ptr;
                    } else if (entry.d_tag == DT_RUNPATH) {
                        runpath_offset = entry.d_un.d_val;
                    } else if (entry.d_tag == DT_RPATH) {
                        rpath_offset = entry.d_un.d_val;
                    }
                }

                // DT_RUNPATH 优先于 DT_RPATH（链接器语义）。
                const uint64_t name_offset =
                    runpath_offset != 0 ? runpath_offset : rpath_offset;
                if (string_table != 0 && name_offset != 0) {
                    uint64_t file_offset = 0;
                    if (vaddr_to_offset(loads, string_table, file_offset)) {
                        const std::string value =
                            read_cstring(fd, file_offset + name_offset, 4096);
                        if (!value.empty()) {
                            split_on_colon(value, runpaths);
                            result = !runpaths.empty();
                        }
                    }
                }
            }
        }
    }

    close(fd);
    return result;
}


// ============ 无分配 / 无锁版本（execve hook 专用） ============

namespace {

void copy_cstr_truncated(const char *source, size_t length, char *destination,
                         size_t capacity) {
    if (capacity == 0) {
        return;
    }
    size_t count = length;
    if (count >= capacity) {
        count = capacity - 1;
    }
    if (count > 0) {
        memcpy(destination, source, count);
    }
    destination[count] = '\0';
}

// 从 fd 的指定偏移读出一个以 '\0' 结尾的字符串并写入 out（截断）。
size_t read_cstring_into(int fd, uint64_t offset, char *out, size_t capacity) {
    if (capacity == 0) {
        return 0;
    }
    size_t written = 0;
    uint64_t cursor = offset;
    char chunk[256];
    while (written + 1 < capacity) {
        const ssize_t n = pread(fd, chunk, sizeof(chunk), cursor);
        if (n <= 0) {
            break;
        }
        for (ssize_t i = 0; i < n && written + 1 < capacity; ++i) {
            if (chunk[i] == '\0') {
                out[written] = '\0';
                return written;
            }
            out[written++] = chunk[i];
        }
        cursor += static_cast<uint64_t>(n);
    }
    out[written] = '\0';
    return written;
}

}  // namespace

void inspect_exec_file(const char *path, ExecFileInfo &info) {
    info.kind = ExecFileKind::kOther;
    info.interpreter[0] = '\0';
    info.argument[0] = '\0';
    if (path == nullptr) {
        return;
    }

    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return;
    }

    char buffer[256];
    const ssize_t n = pread(fd, buffer, sizeof(buffer) - 1, 0);
    close(fd);
    if (n < 4) {
        return;
    }
    buffer[n] = '\0';

    if (buffer[0] == 0x7f && buffer[1] == 'E' && buffer[2] == 'L' &&
        buffer[3] == 'F') {
        info.kind = ExecFileKind::kElf;
        return;
    }
    if (buffer[0] != '#' || buffer[1] != '!') {
        return;
    }

    const char *cursor = buffer + 2;
    while (*cursor == ' ' || *cursor == '\t') {
        ++cursor;
    }
    const char *start = cursor;
    while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t' &&
           *cursor != '\n' && *cursor != '\r') {
        ++cursor;
    }
    if (cursor == start) {
        return;
    }
    copy_cstr_truncated(start, static_cast<size_t>(cursor - start),
                        info.interpreter, sizeof(info.interpreter));

    // shebang 只允许一个可选参数（内核语义），读到行尾。
    while (*cursor == ' ' || *cursor == '\t') {
        ++cursor;
    }
    start = cursor;
    while (*cursor != '\0' && *cursor != '\n' && *cursor != '\r') {
        ++cursor;
    }
    if (cursor > start) {
        copy_cstr_truncated(start, static_cast<size_t>(cursor - start),
                            info.argument, sizeof(info.argument));
    }
    info.kind = ExecFileKind::kScript;
}

bool is_elf_file_fast(const char *path) {
    if (path == nullptr) {
        return false;
    }
    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    unsigned char magic[4];
    const ssize_t n = pread(fd, magic, sizeof(magic), 0);
    close(fd);
    return n == static_cast<ssize_t>(sizeof(magic)) && magic[0] == 0x7f &&
           magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
}

size_t read_elf_runpath_into(const char *path, char *out, size_t capacity) {
    if (out == nullptr || capacity == 0) {
        return 0;
    }
    out[0] = '\0';
    if (path == nullptr) {
        return 0;
    }

    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return 0;
    }

    size_t result = 0;
    Elf64_Ehdr header;
    if (pread(fd, &header, sizeof(header), 0) == static_cast<ssize_t>(sizeof(header)) &&
        header.e_ident[EI_MAG0] == ELFMAG0 &&
        header.e_ident[EI_MAG1] == ELFMAG1 &&
        header.e_ident[EI_MAG2] == ELFMAG2 &&
        header.e_ident[EI_MAG3] == ELFMAG3 &&
        header.e_ident[EI_CLASS] == ELFCLASS64 &&
        header.e_ident[EI_DATA] == ELFDATA2LSB &&
        header.e_phoff != 0 && header.e_phnum > 0 &&
        header.e_phentsize == sizeof(Elf64_Phdr)) {
        // 段表最多记录 kMaxLoadSegments 个 PT_LOAD，避免在 vfork 子进程里爆栈。
        constexpr size_t kMaxLoadSegments = 16;
        Elf64_Phdr loads[kMaxLoadSegments];
        size_t load_count = 0;
        uint64_t dynamic_offset = 0;
        uint64_t dynamic_size = 0;

        for (unsigned int i = 0; i < header.e_phnum; ++i) {
            Elf64_Phdr phdr;
            const uint64_t at =
                header.e_phoff + static_cast<uint64_t>(i) * header.e_phentsize;
            if (pread(fd, &phdr, sizeof(phdr), at) !=
                static_cast<ssize_t>(sizeof(phdr))) {
                break;
            }
            if (phdr.p_type == PT_LOAD) {
                if (load_count < kMaxLoadSegments) {
                    loads[load_count++] = phdr;
                }
            } else if (phdr.p_type == PT_DYNAMIC) {
                dynamic_offset = phdr.p_offset;
                dynamic_size = phdr.p_filesz;
            }
        }

        if (dynamic_offset != 0 && dynamic_size >= sizeof(Elf64_Dyn)) {
            uint64_t string_table = 0;
            uint64_t runpath_offset = 0;
            uint64_t rpath_offset = 0;

            // 逐条读取 .dynamic，遇到 DT_NULL 停止；上限防止异常文件死循环。
            const uint64_t max_entries = dynamic_size / sizeof(Elf64_Dyn);
            for (uint64_t i = 0; i < max_entries && i < 1024; ++i) {
                Elf64_Dyn entry;
                if (pread(fd, &entry, sizeof(entry),
                          dynamic_offset + i * sizeof(Elf64_Dyn)) !=
                    static_cast<ssize_t>(sizeof(entry))) {
                    break;
                }
                if (entry.d_tag == DT_NULL) {
                    break;
                }
                if (entry.d_tag == DT_STRTAB) {
                    string_table = entry.d_un.d_ptr;
                } else if (entry.d_tag == DT_RUNPATH) {
                    runpath_offset = entry.d_un.d_val;
                } else if (entry.d_tag == DT_RPATH) {
                    rpath_offset = entry.d_un.d_val;
                }
            }

            // DT_RUNPATH 优先于 DT_RPATH（链接器语义）。
            const uint64_t name_offset =
                runpath_offset != 0 ? runpath_offset : rpath_offset;
            if (string_table != 0 && name_offset != 0) {
                uint64_t file_offset = 0;
                bool mapped = false;
                for (size_t i = 0; i < load_count; ++i) {
                    const Elf64_Phdr &phdr = loads[i];
                    if (string_table >= phdr.p_vaddr &&
                        string_table < phdr.p_vaddr + phdr.p_filesz) {
                        file_offset =
                            phdr.p_offset + (string_table - phdr.p_vaddr);
                        mapped = true;
                        break;
                    }
                }
                if (mapped) {
                    result = read_cstring_into(fd, file_offset + name_offset,
                                               out, capacity);
                }
            }
        }
    }

    close(fd);
    return result;
}

}  // namespace box::io
