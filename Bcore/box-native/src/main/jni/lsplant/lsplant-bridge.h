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
