#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "binder/binder.h"

#include <string.h>

#include "binder/binder_hook.h"
#include "binder/binder_java.h"
#include "binder/binder_registry.h"
#include "log.h"

bool box_binder_install(void) {
    if (!box_binder_java_available()) {
        LOGE("binder: box_binder_install() requires the java bridge");
        return false;
    }
    return box_binder_hook_install();
}

bool box_binder_installed(void) {
    return box_binder_hook_ready() && box_binder_java_available();
}

bool box_binder_register_interface(const char *descriptor) {
    if (!box_binder_java_available()) {
        LOGE("binder: cannot register %s before the java bridge is attached",
             descriptor != NULL ? descriptor : "(null)");
        return false;
    }
    if (descriptor == NULL) {
        return false;
    }
    const size_t length = strnlen(descriptor, BOX_BINDER_MAX_DESCRIPTOR);
    if (length == 0 || length >= BOX_BINDER_MAX_DESCRIPTOR) {
        LOGE("binder: invalid interface descriptor");
        return false;
    }
    if (box_binder_registry_find(descriptor) != NULL) {
        return true;
    }

    void *token = box_binder_java_new_token(descriptor);
    if (token == NULL) {
        LOGE("binder: unable to allocate the java token for %s", descriptor);
        return false;
    }

    const ptrdiff_t index = box_binder_registry_add(descriptor, token);
    if (index < 0) {
        LOGE("binder: failed to register interface %s", descriptor);
        box_binder_java_release_token(token);
        return false;
    }

    const box_binder_interface_t *entry = box_binder_registry_find(descriptor);
    if (entry == NULL) {
        box_binder_java_release_token(token);
        return false;
    }
    if (entry->java_token != token) {
        box_binder_java_release_token(token);
        return true;
    }
    LOGI("binder: registered interface %s", descriptor);
    return true;
}

size_t box_binder_interface_count(void) {
    return box_binder_registry_count();
}

void box_binder_get_stats(box_binder_stats_t *out) {
    if (out == NULL) {
        return;
    }
    box_binder_stats_snapshot(&out->transacts, &out->parsed, &out->matched,
                              &out->intercepted);
}
