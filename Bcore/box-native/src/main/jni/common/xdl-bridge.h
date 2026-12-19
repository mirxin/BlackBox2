#ifndef BOX_COMMON_XDL_BRIDGE_H
#define BOX_COMMON_XDL_BRIDGE_H

#include <link.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xdl.h"

#ifdef __cplusplus
extern "C" {
#endif

// All dlopen/dlsym/dl_iterate_phdr access goes through box_xdl_*.

void *box_xdl_open(const char *lib_name, int flags);

void *box_xdl_close(void *handle);

void *box_xdl_system_handle(const char *lib_name);

bool box_xdl_is_system_library(const char *lib_name);

bool box_xdl_probe_loadable(const char *lib_name);

void *box_xdl_sym(void *handle, const char *symbol, size_t *symbol_size);

void *box_xdl_sym_export(void *handle, const char *symbol, size_t *symbol_size);

void *box_xdl_sym_hidden(void *handle, const char *symbol, size_t *symbol_size);

bool box_xdl_library_info(void *handle, const char **path, uintptr_t *load_bias,
                          const void **phdr, size_t *phnum);

void *box_xdl_system_sym(const char *symbol, size_t *symbol_size);

void *box_xdl_linker_sym(const char *symbol, size_t *symbol_size);

void *box_xdl_lookup(const char *lib_name, const char *symbol, size_t *symbol_size);

void *box_xdl_lookup_export(const char *lib_name, const char *symbol, size_t *symbol_size);
void *box_xdl_lookup_hidden(const char *lib_name, const char *symbol, size_t *symbol_size);

bool box_xdl_address_info(void *address, xdl_info_t *info);

int box_xdl_iterate(int (*callback)(struct dl_phdr_info *info, size_t size, void *data),
                    void *data, int flags);

bool box_xdl_is_loaded(const char *lib_name);

bool box_xdl_main_executable(void **phdr, size_t *phnum, uintptr_t *load_bias);

#ifdef __cplusplus
}
#endif

#endif
