// Compile-time regression: the reusable production boot API must be
// usable without the legacy CPLD board or its model, even when included
// before C++ standard-library headers.
#include "rtl_cpu_65816.h"
#include "rom_download_stream.h"

#if defined(_board_h_) || defined(model_test_hpp)
#error "Public boot API unexpectedly imports legacy board/model headers"
#endif
#if defined(swap) || defined(lo) || defined(hi) || defined(bank) || \
    defined(PC) || defined(CYCLE) || defined(setnz_b) || defined(setnz_w)
#error "Private CPU instruction macros leaked into the public boot API"
#endif

#include <utility>
#include <type_traits>

static_assert(std::is_same_v<decltype(std::swap(std::declval<int&>(),
                                               std::declval<int&>())), void>);
static_assert(CPU_HALT_NONE == 0 && CPU_HALT_SYNC == 3 && CPU_HALT_INVALID == 5);
static_assert(IRQ_STATE_NONE == 0 && IRQ_STATE_PENDING == 1 && IRQ_STATE_SERVING == 2);
