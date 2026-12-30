#ifndef BOX_HIDE_HIDE_H
#define BOX_HIDE_HIDE_H

#include <stdbool.h>
#include <stddef.h>

#include <jni.h>

#include "common/containers.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*box_hide_maps_line_filter_t)(box_buf_t *line);
void box_hide_set_maps_line_filter(box_hide_maps_line_filter_t filter);

typedef void (*box_hide_read_sink_t)(int fd, void *buf, size_t length);
void box_hide_set_read_sink(box_hide_read_sink_t sink);

typedef void (*box_hide_fd_close_sink_t)(int fd);
void box_hide_set_fd_close_sink(box_hide_fd_close_sink_t sink);

bool box_hide_has_map_read_hook(void);
bool box_hide_has_fd_close_hook(void);

int box_hide_install_map_hider(void);

bool box_hide_verify_map_view(void);

bool box_hide_classhide_path(const char *path);

int box_hide_install_fake_prop_hooks(void);

bool box_hide_set_fake_property(const char *name, const char *value);

void box_hide_clear_fake_properties(void);

bool box_hide_apply_fake_build(JNIEnv *env);

typedef bool (*box_hide_extra_disguise_matcher_t)(const char *path);
void box_hide_set_extra_disguise_matcher(box_hide_extra_disguise_matcher_t matcher);

int box_hide_install_phdr_hider(const char *own_directory);
bool box_hide_phdr_hider_installed(void);

void box_hide_preload_init(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HIDE_HIDE_H
