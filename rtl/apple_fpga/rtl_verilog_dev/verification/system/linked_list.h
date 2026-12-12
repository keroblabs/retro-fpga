#ifndef linked_list_h_
#define linked_list_h_

#ifdef __cplusplus
extern "C" {
#endif

////////////////////////////////////////////////////////////////////////////////////////

#include "types.h"

////////////////////////////////////////////////////////////////////////////////////////

typedef struct list_item_t_
{
    struct list_item_t_ * p_next;
    uint8_t data[];

} list_item_t;

typedef struct linked_list_t_
{
    list_item_t * first;
    list_item_t * last;

} linked_list_t;

////////////////////////////////////////////////////////////////////////////////////////

void linked_list_init(linked_list_t * linked_list);
void linked_list_add(linked_list_t * linked_list, list_item_t * item);

list_item_t * linked_list_iterate(linked_list_t * linked_list, list_item_t * ref);

////////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* linked_list_h_ */
