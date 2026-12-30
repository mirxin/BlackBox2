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
#include "link/link.h"

#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#include "io/io.h"
#include "log.h"
#include "vm_vpid.h"

static const int k_bootstrap_wait_ms = 3000;

typedef struct link_client_local_state {
    pthread_mutex_t mutex;
    // region_mutex guards the outbox/inbox pointers and ring access; lock order is
    // mutex -> region_mutex.
    pthread_mutex_t region_mutex;
    box_link_client_info_t info;
    box_link_remote_config_t config;
    _Atomic int hidden_count;
    box_link_shm_region_t *outbox;
    box_link_shm_region_t *inbox;
} link_client_local_state_t;

// Never lock a state inherited across fork: its mutex may be held by a dead thread.
static _Atomic(link_client_local_state_t *) g_state_slot = NULL;
static _Atomic int32_t g_state_pid = 0;
static _Atomic int32_t g_state_reset_pid = 0;

static link_client_local_state_t *local_state_create(void) {
    link_client_local_state_t *state =
            (link_client_local_state_t *)calloc(1, sizeof(link_client_local_state_t));
    if (state == NULL) {
        return NULL;
    }
    pthread_mutex_init(&state->mutex, NULL);
    pthread_mutex_init(&state->region_mutex, NULL);
    box_link_client_info_init(&state->info);
    box_link_remote_config_init(&state->config);
    atomic_store_explicit(&state->hidden_count, 0, memory_order_relaxed);
    return state;
}

static void local_state_destroy(link_client_local_state_t *state) {
    if (state == NULL) {
        return;
    }
    pthread_mutex_destroy(&state->region_mutex);
    pthread_mutex_destroy(&state->mutex);
    free(state);
}

static link_client_local_state_t *install_local_state(int32_t pid) {
    for (;;) {
        link_client_local_state_t *fresh = local_state_create();
        if (fresh == NULL) {
            return NULL;
        }
        link_client_local_state_t *expected = NULL;
        if (atomic_compare_exchange_strong_explicit(&g_state_slot, &expected, fresh,
                                                    memory_order_acq_rel,
                                                    memory_order_acquire)) {
            atomic_store_explicit(&g_state_pid, pid, memory_order_release);
            return fresh;
        }
        local_state_destroy(fresh);
        link_client_local_state_t *existing =
                atomic_load_explicit(&g_state_slot, memory_order_acquire);
        if (existing != NULL) {
            return existing;
        }
    }
}

static link_client_local_state_t *state(void) {
    const int32_t pid = (int32_t)getpid();
    if (atomic_load_explicit(&g_state_pid, memory_order_acquire) == pid) {
        link_client_local_state_t *current =
                atomic_load_explicit(&g_state_slot, memory_order_acquire);
        if (current != NULL) {
            return current;
        }
        return install_local_state(pid);
    }

    int32_t previous = atomic_load_explicit(&g_state_reset_pid, memory_order_acquire);
    if (previous != pid &&
        atomic_compare_exchange_strong_explicit(&g_state_reset_pid, &previous, pid,
                                                memory_order_acq_rel, memory_order_acquire)) {
        link_client_local_state_t *old =
                atomic_load_explicit(&g_state_slot, memory_order_acquire);
        link_client_local_state_t *fresh = local_state_create();
        if (fresh == NULL) {
            atomic_store_explicit(&g_state_slot, NULL, memory_order_release);
            atomic_store_explicit(&g_state_pid, pid, memory_order_release);
            atomic_store_explicit(&g_state_reset_pid, pid, memory_order_release);
            return NULL;
        }
        if (old != NULL) {
            fresh->info = old->info;
            fresh->info.pid = pid;
            fresh->config = old->config;
            atomic_store_explicit(
                    &fresh->hidden_count,
                    atomic_load_explicit(&old->hidden_count, memory_order_acquire),
                    memory_order_release);
        }
        atomic_store_explicit(&g_state_slot, fresh, memory_order_release);
        atomic_store_explicit(&g_state_pid, pid, memory_order_release);
        atomic_store_explicit(&g_state_reset_pid, pid, memory_order_release);
        return fresh;
    }
    if (previous != pid) {
        while (atomic_load_explicit(&g_state_reset_pid, memory_order_acquire) != pid) {
            sched_yield();
        }
    }
    link_client_local_state_t *current =
            atomic_load_explicit(&g_state_slot, memory_order_acquire);
    if (current != NULL) {
        return current;
    }
    return install_local_state(pid);
}

static void *quit_thread(void *argument) {
    (void)argument;
    usleep(100 * 1000);
    kill(getpid(), SIGKILL);
    return NULL;
}

static void schedule_quit(void) {
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    const int result = pthread_create(&thread, &attr, &quit_thread, NULL);
    pthread_attr_destroy(&attr);
    if (result != 0) {
        _exit(0);
    }
}

static void apply_remote_config(const box_link_remote_config_t *config) {
    if (config == NULL) {
        return;
    }
    link_client_local_state_t *current = state();
    if (current != NULL) {
        pthread_mutex_lock(&current->mutex);
        current->config = *config;
        pthread_mutex_unlock(&current->mutex);
    }
    const box_io_redirect_config_t redirect = {
            .user_id = config->user_id,
            .vpid = config->vpid,
            .internal_prefix = config->internal_prefix,
            .external_prefix = config->external_prefix,
            .host_package = config->host_package,
    };
    box_io_configure_redirect(&redirect);
    box_config_set_host_package(config->host_package);
}

static bool invoke_with_region(link_client_local_state_t *current, int32_t function_id,
                               const uint8_t *data, size_t size, box_buf_t *reply) {
    if ((data == NULL && size > 0) || size > BOX_LINK_MAX_PAYLOAD) {
        return false;
    }
    box_wire_writer_t request_body;
    box_wire_writer_init(&request_body);
    box_buf_t inline_payload = BOX_BUF_INIT;
    bool used_region = false;

    if (size > BOX_LINK_INLINE_LIMIT) {
        pthread_mutex_lock(&current->region_mutex);
        if (current->outbox != NULL) {
            used_region = box_link_shm_write_record(current->outbox, data, size);
        }
        pthread_mutex_unlock(&current->region_mutex);
    }
    if (!used_region && size > 0) {
        if (!box_buf_append(&inline_payload, data, size)) {
            box_wire_writer_free(&request_body);
            box_buf_free(&inline_payload);
            return false;
        }
    }

    box_wire_write_i32(&request_body, function_id);
    box_wire_write_i32(&request_body, used_region ? 1 : 0);
    if (used_region) {
        box_wire_write_i32(&request_body, (int32_t)size);
    } else {
        box_wire_write_buf(&request_body, &inline_payload);
    }
    box_buf_free(&inline_payload);

    box_buf_t reply_body = BOX_BUF_INIT;
    box_buf_t *body = box_wire_writer_data(&request_body);
    bool delivered = false;
    if (body != NULL && !body->failed) {
        delivered = box_link_client_request(BOX_LINK_SOCK_INVOKE, body->data, body->size,
                                            &reply_body, 800);
    }
    box_wire_writer_free(&request_body);
    if (!delivered) {
        box_buf_free(&reply_body);
        return false;
    }

    box_wire_reader_t reader;
    box_wire_reader_init(&reader, reply_body.data, reply_body.size);
    int32_t status = BOX_LINK_ERR_REMOTE;
    if (!box_wire_read_i32(&reader, &status) || status != BOX_LINK_OK) {
        box_buf_free(&reply_body);
        return false;
    }
    int32_t reply_region = 0;
    if (!box_wire_read_i32(&reader, &reply_region)) {
        box_buf_free(&reply_body);
        return false;
    }
    box_buf_t payload = BOX_BUF_INIT;
    if (reply_region != 0) {
        int32_t length = 0;
        if (!box_wire_read_i32(&reader, &length) || length < 0 ||
            (size_t)length > BOX_LINK_MAX_PAYLOAD) {
            box_buf_free(&reply_body);
            return false;
        }
        bool matched = false;
        pthread_mutex_lock(&current->region_mutex);
        matched = box_link_shm_read_record(current->inbox, &payload) &&
                  payload.size == (size_t)length;
        pthread_mutex_unlock(&current->region_mutex);
        if (!matched) {
            LOGW("link: the shared region record does not match the declared length");
            box_buf_free(&payload);
            box_buf_free(&reply_body);
            return false;
        }
    } else if (!box_wire_read_bytes(&reader, &payload, BOX_LINK_MAX_PAYLOAD)) {
        box_buf_free(&payload);
        box_buf_free(&reply_body);
        return false;
    }
    box_buf_free(&reply_body);
    if (reply != NULL) {
        box_buf_move(reply, &payload);
    } else {
        box_buf_free(&payload);
    }
    return true;
}

static void on_registered(const box_link_client_info_t *info,
                          const box_link_remote_config_t *config,
                          const box_config_library_sets_t *sets) {
    link_client_local_state_t *current = state();
    if (current == NULL) {
        return;
    }
    if (sets != NULL && !box_config_library_sets_is_empty(sets)) {
        const size_t applied = box_link_set_library_sets(sets);
        atomic_store_explicit(&current->hidden_count, (int)applied, memory_order_release);
    }
    apply_remote_config(config);
    pthread_mutex_lock(&current->mutex);
    current->info = *info;
    current->info.pid = (int32_t)getpid();
    if (info->package_name[0] == '\0' && config->package_name[0] != '\0') {
        box_link_copy_truncated(current->info.package_name,
                                sizeof(current->info.package_name), config->package_name);
    }
    const int32_t log_pid = current->info.pid;
    const int32_t log_user_id = current->info.user_id;
    const int32_t log_vpid = current->info.vpid;
    char log_process_copy[BOX_LINK_MAX_PROCESS_NAME];
    const char *log_process =
            current->info.process_name[0] != '\0' ? current->info.process_name : "unknown";
    box_link_copy_truncated(log_process_copy, sizeof(log_process_copy), log_process);
    pthread_mutex_unlock(&current->mutex);
    LOGI("link: registered as pid=%d (%s, userId=%d, vpid=%d)", log_pid, log_process_copy,
         log_user_id, log_vpid);

    box_link_shm_region_t *outbox = NULL;
    pthread_mutex_lock(&current->region_mutex);
    outbox = current->outbox;
    pthread_mutex_unlock(&current->region_mutex);
    if (outbox != NULL) {
        box_buf_t reply = BOX_BUF_INIT;
        if (!box_link_client_send_fd(BOX_LINK_SOCK_ATTACH_REGION, NULL, 0,
                                     box_link_shm_fd_of(outbox), &reply, 800)) {
            LOGW("link: unable to hand the shared region to the service; "
                 "large payloads will be sent inline");
        }
        box_buf_free(&reply);
    }
}

static void adopt_region(link_client_local_state_t *current, int fd) {
    if (fd < 0) {
        return;
    }
    box_link_shm_region_t *region = box_link_shm_attach(fd);
    if (region == NULL) {
        close(fd);
        return;
    }
    box_link_shm_region_t *previous = NULL;
    pthread_mutex_lock(&current->region_mutex);
    previous = current->inbox;
    current->inbox = region;
    pthread_mutex_unlock(&current->region_mutex);
    box_link_shm_destroy(previous);
}

static void reply_finish(box_wire_writer_t *writer, box_buf_t *reply) {
    box_buf_t *data = box_wire_writer_data(writer);
    if (data != NULL) {
        box_buf_move(reply, data);
    }
    box_wire_writer_free(writer);
}

static bool dispatch(int32_t peer_pid, uint32_t code, const uint8_t *body, size_t size, int fd,
                     box_buf_t *reply) {
    (void)peer_pid;
    box_wire_reader_t reader;
    box_wire_reader_init(&reader, body, size);
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    link_client_local_state_t *current = state();
    if (current == NULL) {
        box_wire_writer_free(&writer);
        return false;
    }

    switch (code) {
        case BOX_LINK_SOCK_ATTACH_REGION: {
            adopt_region(current, fd);
            box_wire_write_i32(&writer, BOX_LINK_OK);
            reply_finish(&writer, reply);
            return true;
        }
        case BOX_LINK_SOCK_QUIT: {
            box_wire_write_i32(&writer, BOX_LINK_OK);
            reply_finish(&writer, reply);
            schedule_quit();
            return true;
        }
        case BOX_LINK_SOCK_SET_HIDDEN_LIBRARIES: {
            box_name_list_t libraries = BOX_NAME_LIST_INIT;
            if (!box_wire_read_strings(&reader, &libraries, BOX_LINK_MAX_HIDDEN_LIBRARIES,
                                       BOX_LINK_MAX_LIBRARY_NAME)) {
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                reply_finish(&writer, reply);
                box_name_list_release(&libraries);
                return true;
            }
            const size_t applied = box_link_set_hidden_libraries(&libraries);
            box_name_list_release(&libraries);
            atomic_store_explicit(&current->hidden_count, (int)applied, memory_order_release);
            box_wire_write_i32(&writer, BOX_LINK_OK);
            box_wire_write_i32(&writer, (int32_t)applied);
            reply_finish(&writer, reply);
            return true;
        }
        case BOX_LINK_SOCK_SET_LIBRARY_SETS: {
            box_config_library_sets_t sets;
            box_config_library_sets_init(&sets);
            if (!box_wire_read_library_sets(&reader, &sets)) {
                box_config_library_sets_free(&sets);
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                reply_finish(&writer, reply);
                return true;
            }
            const size_t applied = box_link_set_library_sets(&sets);
            box_config_library_sets_free(&sets);
            atomic_store_explicit(&current->hidden_count, (int)applied, memory_order_release);
            box_wire_write_i32(&writer, BOX_LINK_OK);
            box_wire_write_i32(&writer, (int32_t)applied);
            reply_finish(&writer, reply);
            return true;
        }
        case BOX_LINK_SOCK_SET_CLIENT_CONFIG: {
            box_link_remote_config_t config;
            box_link_remote_config_init(&config);
            if (!box_wire_read_remote_config(&reader, &config)) {
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                reply_finish(&writer, reply);
                return true;
            }
            apply_remote_config(&config);
            box_wire_write_i32(&writer, BOX_LINK_OK);
            reply_finish(&writer, reply);
            return true;
        }
        case BOX_LINK_SOCK_INVOKE: {
            int32_t function_id = 0;
            int32_t use_region = 0;
            if (!box_wire_read_i32(&reader, &function_id) ||
                !box_wire_read_i32(&reader, &use_region)) {
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                box_wire_write_i32(&writer, 0);
                reply_finish(&writer, reply);
                return true;
            }
            box_buf_t payload = BOX_BUF_INIT;
            if (use_region != 0) {
                int32_t length = 0;
                if (!box_wire_read_i32(&reader, &length) || length < 0 ||
                    (size_t)length > BOX_LINK_MAX_PAYLOAD) {
                    box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                    box_wire_write_i32(&writer, 0);
                    reply_finish(&writer, reply);
                    return true;
                }
                bool matched = false;
                pthread_mutex_lock(&current->region_mutex);
                matched = box_link_shm_read_record(current->inbox, &payload) &&
                          payload.size == (size_t)length;
                pthread_mutex_unlock(&current->region_mutex);
                if (!matched) {
                    box_buf_free(&payload);
                    box_wire_write_i32(&writer, BOX_LINK_ERR_REMOTE);
                    box_wire_write_i32(&writer, 0);
                    reply_finish(&writer, reply);
                    return true;
                }
            } else if (!box_wire_read_bytes(&reader, &payload, BOX_LINK_MAX_PAYLOAD)) {
                box_buf_free(&payload);
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                box_wire_write_i32(&writer, 0);
                reply_finish(&writer, reply);
                return true;
            }

            box_buf_t result = BOX_BUF_INIT;
            if (!box_link_dispatch_handler(function_id, payload.data, payload.size, &result)) {
                box_buf_free(&payload);
                box_buf_free(&result);
                box_wire_write_i32(&writer, BOX_LINK_ERR_REMOTE);
                box_wire_write_i32(&writer, 0);
                reply_finish(&writer, reply);
                return true;
            }
            box_buf_free(&payload);

            bool reply_region = false;
            if (result.size > BOX_LINK_INLINE_LIMIT) {
                pthread_mutex_lock(&current->region_mutex);
                if (current->outbox != NULL) {
                    reply_region = box_link_shm_write_record(current->outbox, result.data,
                                                             result.size);
                }
                pthread_mutex_unlock(&current->region_mutex);
            }
            if (reply_region) {
                box_wire_write_i32(&writer, BOX_LINK_OK);
                box_wire_write_i32(&writer, 1);
                box_wire_write_i32(&writer, (int32_t)result.size);
            } else if (result.size > BOX_LINK_MAX_PAYLOAD) {
                LOGW("link: handler %d produced %zu bytes (limit %zu); rejected", function_id,
                     result.size, (size_t)BOX_LINK_MAX_PAYLOAD);
                box_wire_write_i32(&writer, BOX_LINK_ERR_TOO_LARGE);
                box_wire_write_i32(&writer, 0);
            } else {
                box_wire_write_i32(&writer, BOX_LINK_OK);
                box_wire_write_i32(&writer, 0);
                box_wire_write_buf(&writer, &result);
            }
            box_buf_free(&result);
            reply_finish(&writer, reply);
            return true;
        }
        default:
            break;
    }
    box_wire_writer_free(&writer);
    return false;
}

static int32_t resolve_vpid(void) {
    const char *value = getenv(BOX_PRELOAD_VPID_ENV_NAME);
    if (value != NULL && value[0] != '\0') {
        char *end = NULL;
        const long parsed = strtol(value, &end, 10);
        if (end != value && *end == '\0' && parsed >= 0 && parsed <= 0x7FFFFFFF) {
            return (int32_t)parsed;
        }
    }
    return BOX_PRELOAD_VPID_UNKNOWN;
}

static void prepare_state(int32_t vpid, bool is_child) {
    box_link_client_info_t seed;
    box_link_client_info_init(&seed);
    seed.pid = (int32_t)getpid();
    seed.vpid = vpid;
    seed.parent_vpid = is_child ? vpid : BOX_LINK_ROOT_PARENT_VPID;

    link_client_local_state_t *current = state();
    if (current == NULL) {
        return;
    }
    pthread_mutex_lock(&current->mutex);
    current->info = seed;
    pthread_mutex_unlock(&current->mutex);
    pthread_mutex_lock(&current->region_mutex);
    if (current->outbox == NULL) {
        current->outbox = box_link_shm_create();
    }
    pthread_mutex_unlock(&current->region_mutex);
}

static int32_t own_vpid_or(int32_t fallback) {
    link_client_local_state_t *current = state();
    if (current == NULL) {
        return fallback;
    }
    pthread_mutex_lock(&current->mutex);
    const int32_t vpid = current->info.vpid >= 0 ? current->info.vpid : fallback;
    pthread_mutex_unlock(&current->mutex);
    return vpid;
}

void box_link_preload_init(void) {
    const int32_t vpid = resolve_vpid();

    if (vpid < 0) {
        prepare_state(BOX_PRELOAD_VPID_UNKNOWN, false);
        return;
    }

    prepare_state(vpid, true);
    box_link_client_info_t seed;
    box_link_client_info_init(&seed);
    seed.pid = (int32_t)getpid();
    seed.vpid = vpid;
    seed.parent_vpid = vpid;
    if (!box_link_client_start(&seed, true, &dispatch, &on_registered)) {
        LOGW("link: unable to start the socket transport");
        return;
    }

    if (box_link_client_wait_for_first_config(k_bootstrap_wait_ms)) {
        const int32_t own_vpid = own_vpid_or(vpid);
        box_io_set_vpid(own_vpid);
        LOGI("link: clientconfig received (vpid=%d, parent=%d); continuing preload", own_vpid,
             vpid);
    } else {
        LOGW("link: clientconfig not received within %d ms (vpid=%d); continuing",
             k_bootstrap_wait_ms, vpid);
    }
}

bool box_link_set_vpid(int32_t vpid, bool wait_for_config) {
    if (vpid < 0) {
        return false;
    }
    box_io_set_vpid(vpid);
    prepare_state(vpid, false);

    box_link_client_info_t seed;
    box_link_client_info_init(&seed);
    seed.pid = (int32_t)getpid();
    seed.vpid = vpid;
    seed.parent_vpid = BOX_LINK_ROOT_PARENT_VPID;
    if (!box_link_client_start(&seed, false, &dispatch, &on_registered)) {
        return false;
    }
    if (!wait_for_config) {
        return true;
    }
    const bool ready = box_link_client_wait_for_first_config(k_bootstrap_wait_ms);
    if (!ready) {
        LOGW("link: clientconfig not received within %d ms (vpid=%d)", k_bootstrap_wait_ms,
             vpid);
    }
    return ready;
}

bool box_link_client_invoke_service(int32_t function_id, const uint8_t *data, size_t size,
                                   box_buf_t *reply) {
    link_client_local_state_t *current = state();
    if (current == NULL) {
        return false;
    }
    if (!box_link_client_connected()) {
        return false;
    }
    return invoke_with_region(current, function_id, data, size, reply);
}
