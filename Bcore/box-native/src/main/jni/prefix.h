// vmpreload / vmcore 的预编译头。
//
// C 重写后这里只剩 C / POSIX / bionic 头，不再有任何 C++ 标准库。两个 C++ 桥接 TU
// （hook/lsplt_bridge.cpp、lsplant/lsplant_bridge.cpp）不用这份 PCH。

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
