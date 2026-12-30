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
#ifndef BOX_LINK_LINK_SERVICE_H
#define BOX_LINK_LINK_SERVICE_H

// 服务进程（宿主 :black）侧的 link 端点。编译进 libbmlink.so，只在宿主进程里存在。
//
// 职责：
//   1. 在抽象命名空间上监听，接收任何被 LD_PRELOAD 的进程的注册（不论它有没有
//      ART —— 访客用 ProcessBuilder 起的 `ls` 也会连上来）；
//   2. 把连上来的 pid 归属到某个虚拟应用：身份由 Java 侧注册的解析器给出 ——
//      客户端报自己的 vpid 时走 VpidResolver，报的是父进程的 vpid（exec 继承来的
//      BOX_VPID / fork 继承来的状态）时走 ChildResolver 现分配一个；都没有再退回
//      ClientResolver（内部走 BProcessManager.findProcessByPid）与客户端自报的
//      身份，最后沿 ppid 链找已注册的虚拟进程祖先；
//   3. 向已注册的进程下发：自杀 / 隐藏 so 列表 / 运行时配置（目录前缀等）；
//   4. 反向调用子进程里注册的 native 函数（大载荷走共享内存）。
//
// 为什么这里没有 binder：native 侧要当 binder 服务端，得先有一个 AIBinder*，它只能
// 来自 AIBinder_fromJavaBinder（需要 ART）或向 servicemanager 注册（需要应用域没有
// 的 SELinux 权限）；binder 句柄又不能经 SCM_RIGHTS 传递，fork 继承的 /dev/binder
// 也因 binder_proc 是 per-open 而不可复用。所以纯 native 进程的通道只能是自己
// 的 socket。
//
// 与 link_client.c 的分工：那边是「进程被谁管」，这边是「管着谁」。
//
// C: 旧实现是 class LinkService 的静态成员函数与嵌套 typedef；C 里没有 class 也没有
//    成员类型，统一改成文件级 box_link_service_* 自由函数与顶层 typedef。函数体与
//    注释逐条保留，只有「返回值/参数里的 C++ 容器」换了 C 表达：
//      std::vector<Link::ClientInfo>  -> 调用方提供缓冲 + 计数
//      std::vector<std::string>       -> box_name_list_t
//      Config::LibrarySets            -> box_config_library_sets_t
//      Link::RemoteConfig             -> box_link_remote_config_t
//      std::vector<uint8_t>* reply    -> box_buf_t *

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/containers.h"
#include "config/config.h"
#include "link/link.h"

#ifdef __cplusplus
extern "C" {
#endif

// 把一个 pid 解析成虚拟应用身份。pid 来自 SO_PEERCRED（内核可信）。
// 返回 false 表示这个 pid 不属于任何虚拟应用（宿主自己的辅助进程等）。
typedef bool (*box_link_service_client_resolver_t)(int32_t pid, box_link_client_info_t *info);

// 按 vpid 解析完整 clientconfig（身份 + 运行期配置）。vpid 是客户端在注册请求里
// 上报的唯一身份键；pid 仍以 SO_PEERCRED 为准，由调用方覆盖。
//
// 返回 false 表示这个 vpid 不在注册表里（service 侧查不到 ProcessRecord），
// 此时退回按 pid 的三级解析 + 兜底配置。
typedef bool (*box_link_service_vpid_resolver_t)(int32_t vpid, box_link_client_info_t *info,
                                                 box_link_remote_config_t *config);

// 给「只报了父进程 vpid」的子孙进程分配 vpid 并登记。parent_vpid 来自客户端的
// 注册请求，pid 来自 SO_PEERCRED。实现方（Java）负责从子进程池里取号、把记录
// 登记到进程管理里，并回填 clientconfig —— 返回 false 表示父 vpid 查不到或池子
// 已满，此时客户端会按退避重试。
typedef bool (*box_link_service_child_resolver_t)(int32_t parent_vpid, int32_t pid,
                                                  box_link_client_info_t *info,
                                                  box_link_remote_config_t *config);

// 给一个已解析的身份构造运行时配置（虚拟根目录、外部虚拟根目录、宿主包名）。
// 每个虚拟应用的前缀不同，所以必须逐个算，不能用一份全局配置。
// 返回 false 表示算不出来，此时用 box_link_service_set_remote_config 的兜底值。
//
// C: 旧实现是 `const Link::ClientInfo &` 引用参数；C 里改成 const 指针。
typedef bool (*box_link_service_config_resolver_t)(const box_link_client_info_t *info,
                                                   box_link_remote_config_t *config);

// 对端断开时回调（客户端连接关闭 = 该 pid 的 link 会话结束）。Java 侧用它回收
// 子孙进程记录 —— 那些进程没有 binder 记录，linkToDeath 那条路走不到它们身上。
typedef void (*box_link_service_client_gone_t)(int32_t pid);

// 安装解析器（Java 侧在 LinkEncapsulation.init() 里装）。可为 NULL：那样就只能靠
// pid 解析 / 祖先链，配置退回到 box_link_service_set_remote_config 的兜底值。
void box_link_service_set_resolver(box_link_service_client_resolver_t client_resolver,
                                   box_link_service_config_resolver_t config_resolver);

// 安装按 vpid 的 clientconfig 解析器（Java 侧在 LinkEncapsulation.init() 里装）。
// 装了之后注册表优先用它：vpid → 完整身份 + 配置，一次到位。
void box_link_service_set_vpid_resolver(box_link_service_vpid_resolver_t vpid_resolver);

// 安装子孙进程的登记器（Java 侧在 LinkEncapsulation.init() 里装）。注册请求里
// isChild == 1 时走它：客户端报的是父进程的 vpid，由它分配新 vpid 并登记记录。
void box_link_service_set_child_resolver(box_link_service_child_resolver_t child_resolver);

// 对端断开时回调的安装点。传 NULL 取消。
void box_link_service_set_client_gone(box_link_service_client_gone_t client_gone);

// 打开 socket 通道（AF_UNIX / SOCK_SEQPACKET 抽象命名空间 `\0blackbox.link.<uid>`）。
// 地址只由 uid 推导，不需要任何环境变量。幂等。
// 返回 false 表示抽象地址 bind/listen 失败（极少见）。
bool box_link_service_socket_start(uint32_t uid);

// 当前已注册的进程数。
size_t box_link_service_client_count(void);

// 已知客户端的快照（按注册顺序）。
//
// C: 旧实现返回 std::vector<Link::ClientInfo>；C 里改成「调用方提供缓冲 + 容量」。
//    返回值为快照时刻注册表里的客户端总数（注意：可能大于 capacity，语义与
//    snprintf 相同），写入 out 的条数最多 capacity 条。用法：
//        size_t total = box_link_service_snapshot_clients(NULL, 0);
//        ... 按 total 分配 ...
//        size_t written = box_link_service_snapshot_clients(out, total);
//    out 可为 NULL（此时 capacity 必须是 0，只取计数）。
size_t box_link_service_snapshot_clients(box_link_client_info_t *out, size_t capacity);

// ---- 下发 ----

// 框架自有 native 制品的整份名单（隐藏 / 自身 / shim / 自有目录）。
// 记住并广播给所有已注册客户端，返回成功推送的客户端数。之后新注册的客户端会在
// 注册回包里直接收到同一份 —— 这是「不再各处硬编码」的落点：名单的权威来源是
// 宿主 Java 侧（LinkEncapsulation），native 只是执行者。
//
// C: 旧实现收 const Config::LibrarySets&；C 里收 const 指针，NULL 时返回 0。
size_t box_link_service_set_library_sets(const box_config_library_sets_t *sets);

// 隐藏 so 列表：只换「隐藏」那一份表，其余三份沿用上次下发的值。
// 返回成功推送的客户端数；之后新注册的客户端会在注册回包里直接收到同一份。
//
// C: 旧实现收 std::vector<std::string>；C 里收 box_name_list_t，NULL 时返回 0。
size_t box_link_service_set_hidden_libraries(const box_name_list_t *libraries);

// 兜底运行时配置：记住并广播。装了 ConfigResolver 时优先用解析器的结果，
// 这份只在解析器不可用（或它返回 false）时生效。
//
// C: 旧实现收 const Link::RemoteConfig&；C 里收 const 指针，NULL 时返回 0。
size_t box_link_service_set_remote_config(const box_link_remote_config_t *config);

// 让指定 pid 的子进程自杀。pid <= 0 表示广播给所有客户端。
// 返回成功送达的客户端数（送达不等于进程已经退出）。
size_t box_link_service_quit(int32_t pid);

// 反向调用子进程注册的函数。reply 可为 NULL。
//
// C: 旧实现用 std::vector<uint8_t> *reply；C 里用可增长字节缓冲 box_buf_t *
//    （为空也是一致的零值 {NULL, 0, 0, false}）。
bool box_link_service_invoke_client(int32_t pid, int32_t function_id, const uint8_t *data,
                                    size_t size, box_buf_t *reply);

// 关闭监听并清空注册表。进程退出时可选调用（不做也不会泄漏，注册表是不析构的）。
void box_link_service_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_LINK_LINK_SERVICE_H
