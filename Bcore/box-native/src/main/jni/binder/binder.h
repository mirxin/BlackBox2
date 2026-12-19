#ifndef BOX_BINDER_BINDER_H
#define BOX_BINDER_BINDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct box_binder_stats {
    uint64_t transacts;
    uint64_t parsed;
    uint64_t matched;
    uint64_t intercepted;
} box_binder_stats_t;

bool box_binder_install(void);
bool box_binder_installed(void);
bool box_binder_register_interface(const char *descriptor);
size_t box_binder_interface_count(void);
void box_binder_get_stats(box_binder_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif
