#ifndef BOX_BINDER_BINDER_REGISTRY_H
#define BOX_BINDER_BINDER_REGISTRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "binder/binder_parcel.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Keep in sync with NativeBinderRegistry.INTERFACES length. */
#define BOX_BINDER_MAX_INTERFACES 128

typedef struct box_binder_interface {
    char descriptor[BOX_BINDER_MAX_DESCRIPTOR];
    void *java_token;
} box_binder_interface_t;

ptrdiff_t box_binder_registry_add(const char *descriptor, void *java_token);
const box_binder_interface_t *box_binder_registry_find(const char *descriptor);
size_t box_binder_registry_count(void);

#ifdef __cplusplus
}
#endif

#endif
