#ifndef system_timer_h_
#define system_timer_h_

//////////////////////////////////////////////////////////////////////////////////////

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

//////////////////////////////////////////////////////////////////////////////////////

bool_t system_timer_init(void);
uint64_t system_timer_get_us(void);
uint32_t system_timer_get_ms(void);

/* Absolute monotonic deadlines are in microseconds. */
#define SYSTEM_TIMER_DISARMED UINT64_MAX
uint64_t system_timer_deadline_after_ms(uint32_t delay_ms);
bool_t system_timer_deadline_reached(uint64_t deadline_us);

//////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* system_timer_h_ */
