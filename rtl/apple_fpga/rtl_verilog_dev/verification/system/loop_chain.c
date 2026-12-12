#include "loop_chain.h"
#include "linked_list.h"

////////////////////////////////////////////////////////////////////////////////////

typedef struct loop_chain_data_t_
{
    list_item_t p_list;

    loop_hdl_t call_hdl;
    uint32_t priority;
    void * p_data;

} loop_chain_data_t;

typedef struct loop_data_t_
{
    linked_list_t loop_list;

} loop_data_t;

////////////////////////////////////////////////////////////////////////////////////

loop_data_hdl_t * loop_chain_init(void)
{
    loop_data_t * loop_data = (loop_data_t *)malloc(sizeof(loop_data_t));
    if (loop_data != NULL)
    {
        linked_list_init(&loop_data->loop_list);
    }

    return (loop_data_hdl_t *)loop_data;
}

void loop_chain_add(loop_data_hdl_t * loop_hdl, uint32_t priority, loop_hdl_t call_hdl, void * p_data)
{
    loop_data_t * loop_data = (loop_data_t *)loop_hdl;
    loop_chain_data_t * loop_item = (loop_chain_data_t *)malloc(sizeof(loop_chain_data_t));
    if (loop_item == NULL) return;

    linked_list_add(&loop_data->loop_list, &loop_item->p_list);
    loop_item->call_hdl = call_hdl;
    loop_item->priority = priority;
    loop_item->p_data = p_data;
}

void loop_chain_run(loop_data_hdl_t * loop_hdl)
{
    loop_data_t * loop_data = (loop_data_t *)loop_hdl;
    loop_chain_data_t * loop_item = NULL;

    while ((loop_item = (loop_chain_data_t *)linked_list_iterate(&loop_data->loop_list, (list_item_t *)loop_item)) != NULL)
    {
        loop_item->call_hdl(loop_item->p_data);
    }
}
