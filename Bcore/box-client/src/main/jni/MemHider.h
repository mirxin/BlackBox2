//
// Created for BlackBox Project
// Memory hiding module to bypass anti-cheat detection
//

#ifndef BLACKBOX_MEMHIDER_H
#define BLACKBOX_MEMHIDER_H

#include <jni.h>
#include <unistd.h>

namespace BlackBox {

class MemHider {
public:
    // Initialize the memory hider
    static void initialize();

    // Start hiding memory regions
    static void startHiding();

    // Stop hiding memory regions
    static void stopHiding();

    // Add a memory region to hide by address range
    static void addHiddenRange(uintptr_t start, uintptr_t end, const char* description);

    // Add a memory region to hide by name pattern (e.g., "libart.so" or "pine")
    static void addHiddenPattern(const char* pattern);
    
    // Check if an address range should be hidden
    static bool shouldHide(uintptr_t start, uintptr_t end);
    
    // Public static accessors for hook functions
    static bool isHidingActive() { return isHiding; }
    
private:
    static bool isInitialized;
    static bool isHiding;
};

} // namespace BlackBox

#endif //BLACKBOX_MEMHIDER_H