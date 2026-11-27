// What the thread sanitizer needs of the tests (the tsan preset; docs/testing.md).

#if defined(__SANITIZE_THREAD__)

#include <cstdlib>

// The first race ends a test, and so fails it.
extern "C" const char* __tsan_default_options() { // NOLINT: the sanitizer's name for it
    return "halt_on_error=1";
}

namespace {

// The GPU's tests draw on Mesa's software driver alone: Nvidia's starts threads the sanitizer
// never hears of, and falls over in them. Set before anything loads Vulkan.
[[maybe_unused]] const int software_vulkan = setenv("VK_LOADER_DRIVERS_SELECT", "*lvp*", 1);

} // namespace

#endif
