LOCAL_PATH := $(call my-dir)
MAIN_LOCAL_PATH := $(call my-dir)

# 主Hook库
include $(CLEAR_VARS)

# 根据架构设置模块名
ifeq ($(TARGET_ARCH_ABI),arm64-v8a)
LOCAL_MODULE := jvmhook64
else
LOCAL_MODULE := jvmhook
endif

# 编译选项
LOCAL_CFLAGS := -Wno-error=format-security -fpermissive -O2
LOCAL_CFLAGS += -DLOG_TAG=\"JVMHook\"
LOCAL_CFLAGS += -fno-rtti -fno-exceptions
LOCAL_CFLAGS += -DANDROID_API=$(TARGET_SDK_VERSION)

LOCAL_CPPFLAGS := -std=c++17

# 包含路径
LOCAL_C_INCLUDES := $(MAIN_LOCAL_PATH)
LOCAL_C_INCLUDES += $(MAIN_LOCAL_PATH)/include
LOCAL_C_INCLUDES += $(NDK_ROOT)/sysroot/usr/include

# 源文件（仅实际存在的文件）
LOCAL_SRC_FILES := \
    hook_manager.cpp \
    jvm_hook.cpp

# 链接库
LOCAL_LDLIBS := -llog -ldl -lz
LOCAL_LDFLAGS := -Wl,--gc-sections

# C++运行时库（通过APP_STL设置）
# LOCAL_STATIC_LIBRARIES := c++_static

include $(BUILD_SHARED_LIBRARY)