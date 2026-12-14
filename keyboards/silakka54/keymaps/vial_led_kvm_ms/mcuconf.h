#pragma once

#include_next <mcuconf.h>

#undef RP_CORE1_START
#define RP_CORE1_START TRUE

#undef RP_CORE1_ENTRY_POINT
#define RP_CORE1_ENTRY_POINT ms_core1_entry

#undef RP_CORE1_STACK_END
#define RP_CORE1_STACK_END __c1_process_stack_end__
