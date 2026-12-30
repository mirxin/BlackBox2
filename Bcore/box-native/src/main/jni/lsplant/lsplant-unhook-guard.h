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
#pragma once

#include <jni.h>

namespace box {

class LsplantUnhookGuard {
public:
    struct Redirect {
        void *target_art_method;
        void *saved_art_method;
        jobject backup;
        bool applied;
    };

    static void Record(JNIEnv *env, jobject target, jobject backup);
    static Redirect BeforeUnhook(JNIEnv *env, jobject target);
    static void AfterUnhook(JNIEnv *env, const Redirect &redirect, bool unhooked);
};

}  // namespace box
