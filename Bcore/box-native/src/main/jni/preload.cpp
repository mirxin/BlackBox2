#include <stdlib.h>
#include <unistd.h>

#include <mutex>
#include <vector>

#include "hide/hide.h"
#include "hook/hook.h"
#include "io/io.h"
#include "link/link.h"
#include "log.h"
#include "preload.h"
#include "syscall/syscall.h"
#include "vm_vpid.h"

namespace box {
namespace {

struct ModuleEntry {
    const char *name;
    Preload::InitCallback callback;
    int priority;
};

std::mutex &registry_mutex() {
    static std::mutex *mutex = new std::mutex();
    return *mutex;
}

std::vector<ModuleEntry> &registry() {
    static std::vector<ModuleEntry> *modules = new std::vector<ModuleEntry>();
    return *modules;
}

bool &has_run() {
    static bool ran = false;
    return ran;
}

// priority 越小越先执行：link 必须先阻塞到 clientconfig 下发，其余模块都依赖它。
void register_builtin_modules() {
    Preload::register_module("link", &Link::preload_init, 0);
    Preload::register_module("hide", &Hide::preload_init, 100);
    Preload::register_module("io", &Io::preload_init, 200);
    Preload::register_module("syscall", &Syscall::preload_init, 300);
}

void sort_by_priority(std::vector<ModuleEntry> *modules) {
    for (size_t i = 1; i < modules->size(); ++i) {
        const ModuleEntry entry = (*modules)[i];
        size_t j = i;
        while (j > 0 && (*modules)[j - 1].priority > entry.priority) {
            (*modules)[j] = (*modules)[j - 1];
            --j;
        }
        (*modules)[j] = entry;
    }
}

}  // namespace

void Preload::register_module(const char *name, InitCallback callback, int priority) {
    if (callback == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(registry_mutex());
    ModuleEntry entry;
    entry.name = name != nullptr ? name : "anonymous";
    entry.callback = callback;
    entry.priority = priority;
    registry().push_back(entry);
}

int Preload::run() {
    register_builtin_modules();

    std::vector<ModuleEntry> modules;
    {
        std::lock_guard<std::mutex> lock(registry_mutex());
        if (has_run()) {
            LOGD("preload: already executed; skip");
            return 0;
        }
        has_run() = true;
        modules = registry();
    }

    sort_by_priority(&modules);

    LOGI("preload: running %zu module(s) in pid %d", modules.size(), getpid());

    Hook::log_config();
    if (!Hook::prepare()) {
        LOGW("preload: PLT hook backend unavailable; inline backend (%s) only",
             Hook::inline_backend_name());
    }

    for (const ModuleEntry &module : modules) {
        LOGI("preload: initializing module %s (priority=%d)", module.name, module.priority);
        module.callback();
    }
    return static_cast<int>(modules.size());
}

bool Preload::is_enabled() {
    const char *value = getenv(kVpidEnvName);
    if (value == nullptr || value[0] == '\0') {
        return false;
    }
    char *end = nullptr;
    const long parsed = strtol(value, &end, 10);
    return end != value && parsed >= 0;
}

}  // namespace box

extern "C" __attribute__((constructor)) void vm_preload_init() {
    if (!box::Preload::is_enabled()) {
        return;
    }
    box::Preload::run();
}
