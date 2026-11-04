#include "common/thread_name.h"

#if defined(__linux__)
#include <pthread.h>
#endif

void name_this_thread(const std::string& name) {
#if defined(__linux__)
    constexpr std::size_t longest = 15; // Linux allows 16 bytes with the terminator
    pthread_setname_np(pthread_self(), name.substr(0, longest).c_str());
#else
    (void)name;
#endif
}
