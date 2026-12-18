#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "common/util.h"
#include "exec/exec.h"

// 全走 sys_*：在 execve hook 内不能再触发 open/stat/pread 重定向与递归。

// C: 旧实现是 constexpr size_t kMaxLoadSegments；C 里用宏（数组长度需为编译期常量）。
#define BOX_EXEC_MAX_LOAD_SEGMENTS 16

static ssize_t pread_retry(int fd, void *buffer, size_t count, off_t offset) {
    ssize_t result;
    do {
        result = sys_pread(fd, buffer, count, offset);
    } while (result < 0 && errno == EINTR);
    return result;
}

static void copy_cstr_truncated(const char *source, size_t length, char *destination,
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

static size_t read_cstring_into(int fd, uint64_t offset, char *out, size_t capacity) {
    if (capacity == 0) {
        return 0;
    }
    size_t written = 0;
    uint64_t cursor = offset;
    char chunk[256];
    while (written + 1 < capacity) {
        const ssize_t n = pread_retry(fd, chunk, sizeof(chunk), (off_t)cursor);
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
        cursor += (uint64_t)n;
    }
    out[written] = '\0';
    return written;
}

void box_exec_inspect_exec_file(const char *path, box_exec_file_info_t *info) {
    // C: 旧实现是 ExecFileInfo&，空引用不可能存在；C 里指针可以为空，补一条防御性判断。
    if (info == NULL) {
        return;
    }
    info->kind = BOX_EXEC_FILE_OTHER;
    info->interpreter[0] = '\0';
    info->argument[0] = '\0';
    if (path == NULL) {
        return;
    }

    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return;
    }

    char buffer[256];
    const ssize_t n = pread_retry(fd, buffer, sizeof(buffer) - 1, 0);
    sys_close(fd);
    if (n < 4) {
        return;
    }
    buffer[n] = '\0';

    if (buffer[0] == 0x7f && buffer[1] == 'E' && buffer[2] == 'L' && buffer[3] == 'F') {
        info->kind = BOX_EXEC_FILE_ELF;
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
    while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t' && *cursor != '\n' &&
           *cursor != '\r') {
        ++cursor;
    }
    if (cursor == start) {
        return;
    }
    copy_cstr_truncated(start, (size_t)(cursor - start), info->interpreter,
                        sizeof(info->interpreter));

    while (*cursor == ' ' || *cursor == '\t') {
        ++cursor;
    }
    start = cursor;
    while (*cursor != '\0' && *cursor != '\n' && *cursor != '\r') {
        ++cursor;
    }
    if (cursor > start) {
        copy_cstr_truncated(start, (size_t)(cursor - start), info->argument,
                            sizeof(info->argument));
    }
    info->kind = BOX_EXEC_FILE_SCRIPT;
}

bool box_exec_is_elf_file_fast(const char *path) {
    if (path == NULL) {
        return false;
    }
    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    unsigned char magic[4];
    const ssize_t n = pread_retry(fd, magic, sizeof(magic), 0);
    sys_close(fd);
    return n == (ssize_t)sizeof(magic) && magic[0] == 0x7f && magic[1] == 'E' &&
           magic[2] == 'L' && magic[3] == 'F';
}

size_t box_exec_read_elf_runpath_into(const char *path, char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return 0;
    }
    out[0] = '\0';
    if (path == NULL) {
        return 0;
    }

    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return 0;
    }

    size_t result = 0;
    Elf64_Ehdr header;
    if (box_util_pread_exact(fd, &header, sizeof(header), 0) &&
        header.e_ident[EI_MAG0] == ELFMAG0 && header.e_ident[EI_MAG1] == ELFMAG1 &&
        header.e_ident[EI_MAG2] == ELFMAG2 && header.e_ident[EI_MAG3] == ELFMAG3 &&
        header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_ident[EI_DATA] == ELFDATA2LSB &&
        header.e_phoff != 0 && header.e_phnum > 0 &&
        header.e_phentsize == sizeof(Elf64_Phdr)) {
        Elf64_Phdr loads[BOX_EXEC_MAX_LOAD_SEGMENTS];
        size_t load_count = 0;
        uint64_t dynamic_offset = 0;
        uint64_t dynamic_size = 0;

        for (unsigned int i = 0; i < header.e_phnum; ++i) {
            Elf64_Phdr phdr;
            const uint64_t at = header.e_phoff + (uint64_t)i * header.e_phentsize;
            if (!box_util_pread_exact(fd, &phdr, sizeof(phdr), (off_t)at)) {
                break;
            }
            if (phdr.p_type == PT_LOAD) {
                if (load_count < BOX_EXEC_MAX_LOAD_SEGMENTS) {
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

            const uint64_t max_entries = dynamic_size / sizeof(Elf64_Dyn);
            for (uint64_t i = 0; i < max_entries && i < 1024; ++i) {
                Elf64_Dyn entry;
                const uint64_t at = dynamic_offset + i * sizeof(Elf64_Dyn);
                if (!box_util_pread_exact(fd, &entry, sizeof(entry), (off_t)at)) {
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

            const uint64_t name_offset = runpath_offset != 0 ? runpath_offset : rpath_offset;
            if (string_table != 0 && name_offset != 0) {
                uint64_t file_offset = 0;
                bool mapped = false;
                for (size_t i = 0; i < load_count; ++i) {
                    const Elf64_Phdr *phdr = &loads[i];
                    if (string_table >= phdr->p_vaddr &&
                        string_table < phdr->p_vaddr + phdr->p_filesz) {
                        file_offset = phdr->p_offset + (string_table - phdr->p_vaddr);
                        mapped = true;
                        break;
                    }
                }
                if (mapped) {
                    result = read_cstring_into(fd, file_offset + name_offset, out, capacity);
                }
            }
        }
    }

    sys_close(fd);
    return result;
}
