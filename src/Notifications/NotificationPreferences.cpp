#include "Notifications/NotificationPresenter.h"
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#endif

namespace Stack::Notifications {
bool SystemReducedMotion() {
#if defined(_WIN32)
    // Windows updates this accessibility setting independently of rendering.
    // Read it on demand, at most once per second on each consuming thread.
    static thread_local ULONGLONG nextCheck = 0;
    static thread_local bool reduced = false;
    const auto now = GetTickCount64();
    if (now >= nextCheck) {
        BOOL animate = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0))
            reduced = !animate;
        nextCheck = now + 1000;
    }
    return reduced;
#else
    return false;
#endif
}
}
