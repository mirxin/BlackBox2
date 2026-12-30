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

class LsplantHelper {
public:
    typedef void *(*InlineHooker)(void *target, void *replacement);
    typedef bool (*InlineUnhooker)(void *target);

    static bool Init(JNIEnv *env, InlineHooker inline_hooker, InlineUnhooker inline_unhooker,
                     const char *generated_class_name, const char *generated_source_name);
};

}  // namespace box
