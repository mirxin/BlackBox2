// jni/hook_manager.h
#ifndef _HOOK_MANAGER_H
#define _HOOK_MANAGER_H

#include <jni.h>
#include <string>

namespace jvmhook {

// Interface for hook service (mirrors IHookService.aidl)
class IHookService {
public:
    virtual ~IHookService() = default;
    
    virtual bool hookConstructor(const std::string& className,
                                 const std::string& methodSig,
                                 int callbackId) = 0;
    
    virtual bool hookMethod(const std::string& className,
                            const std::string& methodName,
                            const std::string& methodSig,
                            int callbackId) = 0;
    
    virtual bool unhook(int callbackId) = 0;
    
    virtual bool hookFieldGet(const std::string& className,
                              const std::string& fieldName,
                              const std::string& fieldSig,
                              int callbackId) = 0;
    
    virtual bool hookFieldSet(const std::string& className,
                              const std::string& fieldName,
                              const std::string& fieldSig,
                              int callbackId) = 0;
};

} // namespace jvmhook

#endif // _HOOK_MANAGER_H