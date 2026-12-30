/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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
