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
#ifndef BOX_LSPLANT_LSPLANT_BRIDGE_H
#define BOX_LSPLANT_LSPLANT_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include <jni.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void *(*box_lsplant_inline_hooker_t)(void *target, void *replacement);
typedef bool (*box_lsplant_inline_unhooker_t)(void *target);

bool box_lsplant_init(JNIEnv *env, box_lsplant_inline_hooker_t inline_hooker,
                      box_lsplant_inline_unhooker_t inline_unhooker,
                      const char *generated_class_name, const char *generated_source_name);

typedef struct box_lsplant_unhook_redirect {
    void *target_art_method;
    void *saved_art_method;
    jobject backup;
    bool applied;
} box_lsplant_unhook_redirect_t;

void box_lsplant_unhook_guard_record(JNIEnv *env, jobject target, jobject backup);

box_lsplant_unhook_redirect_t box_lsplant_unhook_guard_before_unhook(JNIEnv *env,
                                                                      jobject target);

void box_lsplant_unhook_guard_after_unhook(JNIEnv *env,
                                           const box_lsplant_unhook_redirect_t *redirect,
                                           bool unhooked);

bool InitLsplant(JNIEnv *env);

#ifdef __cplusplus
}
#endif

#endif  // BOX_LSPLANT_LSPLANT_BRIDGE_H
