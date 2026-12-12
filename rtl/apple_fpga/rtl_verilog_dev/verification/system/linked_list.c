#include "linked_list.h"

////////////////////////////////////////////////////////////////////////////////////

void linked_list_init(linked_list_t * linked_list)
{
    linked_list->first = NULL;
    linked_list->last = NULL;
}

void linked_list_add(linked_list_t * linked_list, list_item_t * item)
{
    if (linked_list->first == NULL)
    {
        linked_list->first = item;
    }
    else
    {
        linked_list->last->p_next = item;
    }

    linked_list->last = item;

    item->p_next = NULL;
}

list_item_t * linked_list_iterate(linked_list_t * linked_list, list_item_t * ref)
{
    return ref ? ref->p_next : linked_list->first;
}
