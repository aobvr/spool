#include "spool_core/Version.h"

#ifndef SPOOL_VERSION_STRING
 #error "SPOOL_VERSION_STRING must be defined by libs/spool_core/CMakeLists.txt"
#endif

namespace spool
{
    const char* version() noexcept
    {
        return SPOOL_VERSION_STRING;
    }
}
