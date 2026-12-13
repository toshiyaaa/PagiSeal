#include "platform/KeepAwake.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace pagiseal::app {

#ifdef _WIN32
KeepAwake::KeepAwake() { SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED); }
KeepAwake::~KeepAwake() { SetThreadExecutionState(ES_CONTINUOUS); }
#else
KeepAwake::KeepAwake() = default;
KeepAwake::~KeepAwake() = default;
#endif

} // namespace pagiseal::app
