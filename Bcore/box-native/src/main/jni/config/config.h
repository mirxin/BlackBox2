#ifndef BOX_CONFIG_CONFIG_H
#define BOX_CONFIG_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#include "common/containers.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BOX_CONFIG_MAX_LIBRARIES 64
#define BOX_CONFIG_MAX_DIRECTORIES 16
#define BOX_CONFIG_MAX_LIBRARY_NAME 128
#define BOX_CONFIG_MAX_DIRECTORY_LENGTH 512

typedef struct box_config_library_sets {
    bool has_hidden;
    bool has_self;
    bool has_shim;
    bool has_directories;

    box_name_list_t hidden;
    box_name_list_t shim;
    box_name_list_t self;
    box_name_list_t directories;
} box_config_library_sets_t;

void box_config_library_sets_init(box_config_library_sets_t *sets);

void box_config_library_sets_free(box_config_library_sets_t *sets);

bool box_config_library_sets_is_empty(const box_config_library_sets_t *sets);

size_t box_config_publish(const box_config_library_sets_t *sets);

size_t box_config_publish_hidden(const box_name_list_t *hidden);

typedef void (*box_config_publish_listener_t)(void);
void box_config_set_publish_listener(box_config_publish_listener_t listener);

bool box_config_is_self_library(const char *basename);
bool box_config_is_hidden_library(const char *path_or_name);
bool box_config_is_owned_directory(const char *path);
bool box_config_is_shim_library(const char *basename);

void box_config_set_host_package(const char *package_name);
const char *box_config_host_package(void);

size_t box_config_self_library_count(void);
const char *box_config_self_library_at(size_t index);
size_t box_config_hidden_library_count(void);
const char *box_config_hidden_library_at(size_t index);
size_t box_config_shim_library_count(void);
const char *box_config_shim_library_at(size_t index);
size_t box_config_directory_count(void);
const char *box_config_directory_at(size_t index);

#ifdef __cplusplus
}
#endif

#endif
