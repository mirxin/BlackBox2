#ifndef BOX_EXEC_EXEC_H
#define BOX_EXEC_EXEC_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

#include "hook/hook.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct box_exec_shim_paths {
    char library[PATH_MAX];
    char directory[PATH_MAX];
} box_exec_shim_paths_t;

typedef struct box_exec_env_request {
    char *const *envp;
    const char *guest_elf;
    bool inject_guest;
    const box_exec_shim_paths_t *shim;
} box_exec_env_request_t;

typedef enum box_exec_file_kind {
    BOX_EXEC_FILE_OTHER,
    BOX_EXEC_FILE_SCRIPT,
    BOX_EXEC_FILE_ELF,
} box_exec_file_kind_t;

typedef struct box_exec_file_info {
    box_exec_file_kind_t kind;
    char interpreter[256];
    char argument[256];
} box_exec_file_info_t;

char *const *box_exec_build_exec_env(const box_exec_env_request_t *request);
void box_exec_resolve_guest_shim(const char *self_path, box_exec_shim_paths_t *out);
bool box_exec_is_shim_directory_path(const char *path, const box_exec_shim_paths_t *shim);
void box_exec_inspect_exec_file(const char *path, box_exec_file_info_t *info);
bool box_exec_is_elf_file_fast(const char *path);
size_t box_exec_read_elf_runpath_into(const char *path, char *out, size_t capacity);

extern box_hook_slot_t g_exec_execve;

int hooked_execve(const char *pathname, char *const argv[], char *const envp[]);
void box_exec_prepare_hook(void);
void box_exec_preload_init(void);

#ifdef __cplusplus
}
#endif

#endif
