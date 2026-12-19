#ifndef BOX_BINDER_BINDER_JAVA_H
#define BOX_BINDER_BINDER_JAVA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <jni.h>

#include "binder/binder_registry.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BOX_BINDER_INTERCEPTOR_CLASS \
    "xin/micro/blackbox/client/hook/NativeBinderInterceptor"

#define BOX_BINDER_NOT_HANDLED 0
#define BOX_BINDER_HANDLED 1

bool box_binder_java_attach(JNIEnv *env);
bool box_binder_java_available(void);
void *box_binder_java_new_token(const char *descriptor);
void box_binder_java_release_token(void *token);
int box_binder_java_dispatch(const box_binder_interface_t *iface, uint32_t code,
                             const void *data, void *reply, size_t args_offset);

#ifdef __cplusplus
}
#endif

#endif
