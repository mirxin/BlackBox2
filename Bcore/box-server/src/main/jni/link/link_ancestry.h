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
#ifndef BOX_LINK_LINK_ANCESTRY_H
#define BOX_LINK_LINK_ANCESTRY_H

// 沿 /proc/<pid>/stat 的 ppid 链找一个"已知身份"的祖先进程。
//
// service 侧专属（Bcore/src/main/jni/link/，只编进 libbmlink.so，不进访客 shim）：
// 服务端用它给没有 ART 的 native 子进程归属身份。访客用 ProcessBuilder 起了一个
// `ls -la /`，这个 ls 进程既没有 JavaVM 也不认识环境变量里的虚拟路径，唯一能说明
// "它属于哪个虚拟应用"的线索就是它的父进程链 —— 最终会走到那个有 ART 的访客进程，
// 而后者已经用自己的 ClientInfo 注册过了。唯一调用方是 link_service.c 的
// resolve_client（身份解析的第三级）。
//
// 只做只读的 /proc 解析：不 fork、不分配大缓冲区。它跑在服务进程的连接读线程上，
// fork 和 glob 都可能踩到不可重入的坑，而且解析期间不能把整条连接堵住。
//
// C: 旧实现是 class Ancestry，静态成员函数改成 box_link_ancestry_* 自由函数；
//    Predicate 成员 typedef 改成文件级 typedef（纯函数指针，C 里没有成员类型）。

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 一个 pid 的父进程。失败返回 -1。
int32_t box_link_ancestry_parent_of(int32_t pid);

// 谓词：pid 是否"已注册"。C 里没有 lambda，context 由调用方传入、原样回传。
typedef bool (*box_link_ancestry_predicate_t)(int32_t pid, void *context);

// 从 pid 开始向上找，第一个让 predicate 返回 true 的祖先通过 out_pid 返回。
// 不包含 pid 自身（自身由调用方先查）。最多向上 32 层，防止 /proc 异常时死循环。
bool box_link_ancestry_find_ancestor(int32_t pid, box_link_ancestry_predicate_t predicate,
                                     void *context, int32_t *out_pid);

#ifdef __cplusplus
}
#endif

#endif  // BOX_LINK_LINK_ANCESTRY_H
