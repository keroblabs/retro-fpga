#include "eth_phy.h"
#include "eth_protocol.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    assert(eth_phy_id_ok(0x001c,0xc915));
    assert(eth_phy_id_ok(0x001c,0xc91f));
    assert(!eth_phy_id_ok(0xffff,0xffff));
    assert(!eth_phy_id_ok(0x001c,0xc916+0x10));
    assert(eth_phy_speed(0x24,0x2c00)==10);
    assert(eth_phy_speed(0x24,0x6c00)==100);
    assert(!eth_phy_speed(0x24,0xac00)); // gigabit prohibited
    assert(!eth_phy_speed(0x24,0x4c00)); // half duplex prohibited
    assert(!eth_phy_speed(0x24,0x6400)); // unresolved
    assert(!eth_phy_speed(0x20,0x6c00)); // link down
    assert(!eth_phy_speed(0x04,0x6c00)); // AN incomplete
    assert((PHY_ADVERTISE_10_100_FULL & 0x01e0)==0x0140);
    assert(ETH_FRAME_MAX==1514 && ETH_BURST_MAX<=128);
    puts("PASS Ethernet PHY policy and protocol constants");
    return 0;
}
