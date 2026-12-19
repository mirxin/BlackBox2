#ifndef BOX_BINDER_BINDER_HOOK_H
#define BOX_BINDER_BINDER_HOOK_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool box_binder_hook_install(void);
bool box_binder_hook_ready(void);
void box_binder_stats_snapshot(uint64_t *transacts, uint64_t *parsed, uint64_t *matched,
                               uint64_t *intercepted);

#ifdef __cplusplus
}
#endif

#endif
