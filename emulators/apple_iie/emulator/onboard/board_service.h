#ifndef board_service_h
#define board_service_h

#ifdef __cplusplus
extern "C" {
#endif

#include "board.h"
#include "rtl_cpu_65816.h"
#include "rtl_model.h"
#include "slot_bus.h"

// Service one actual processor cycle through the production CPU/RTL/MMU and
// memory path. The optional external device sees the original CPU bus pins.
void board_service_cpu_cycle(rtl_access_t *cpu, cpld_data_t *cpld,
                             const slot_bus_device_t *external);
bool_t board_service_external_access(cpld_data_t *cpld,
                                    const slot_bus_device_t *external, uint8_t *data_out);
void board_service_validate_data_bus(cpld_data_t *cpld);
uint8_t board_service_resolve_data_bus(cpld_data_t *cpld);

#ifdef __cplusplus
}
#endif

#endif /* board_service_h */
