#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "io/io.h"

static char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == NULL) {
        return NULL;
    }

    const char *reversed = box_io_reverse_redirect_buf(raw);
    if (reversed == NULL) {
        return raw;
    }

    if (buf != NULL) {
        const size_t length = strlen(reversed);
        if (length >= size) {
            errno = ERANGE;
            return NULL;
        }
        memcpy(buf, reversed, length + 1);
        return buf;
    }

    char *duplicate = strdup(reversed);
    if (duplicate == NULL) {
        return raw;
    }
    free(raw);
    return duplicate;
}

int hooked_chdir(const char *pathname) {
    box_io_chdir_fn original = (box_io_chdir_fn)box_hook_slot_get(&g_io_chdir);
    if (pathname == NULL) {
        return original != NULL ? original(pathname) : sys_chdir(pathname);
    }

    const int entry_errno = errno;
    const char *path = box_io_apply_redirect_buf(pathname);
    int result = original != NULL ? original(path) : sys_chdir(path);
    if (result != 0 && errno == ENOENT && path != pathname) {
        result = original != NULL ? original(pathname) : sys_chdir(pathname);
        if (result == 0) {
            errno = entry_errno;
        }
    }
    return result;
}

char *hooked_getcwd(char *buf, size_t size) {
    box_io_getcwd_fn original = (box_io_getcwd_fn)box_hook_slot_get(&g_io_getcwd);
    char *raw = original != NULL ? original(buf, size) : sys_getcwd(buf, size);
    return reverse_getcwd_result(raw, buf, size);
}

char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen) {
    if (size > buflen) {
        errno = ERANGE;
        return NULL;
    }
    box_io_getcwd_chk_fn original = (box_io_getcwd_chk_fn)box_hook_slot_get(&g_io_getcwd_chk);
    char *raw = original != NULL ? original(buf, size, buflen) : sys_getcwd(buf, size);
    return reverse_getcwd_result(raw, buf, size);
}
