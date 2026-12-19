#ifndef BOX_PRELOAD_PRELOAD_H
#define BOX_PRELOAD_PRELOAD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOX_PRELOAD_MODULE_COUNT 5

int box_preload_run(void);

bool box_preload_is_enabled(void);

// BOX_VPID is the only identity source in non-ART exec descendants.
#define BOX_PRELOAD_VPID_ENV_NAME "BOX_VPID"
#define BOX_PRELOAD_VPID_UNKNOWN (-1)

#ifdef __cplusplus
}
#endif

#endif
