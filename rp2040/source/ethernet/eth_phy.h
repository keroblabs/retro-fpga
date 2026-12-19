#ifndef RETRO_ETH_PHY_H
#define RETRO_ETH_PHY_H
#include <stdbool.h>
#include <stdint.h>

// IEEE Clause 22, RTL8211E specific status register.
enum {
    PHY_BMCR = 0, PHY_BMSR = 1, PHY_ID1 = 2, PHY_ID2 = 3,
    PHY_ANAR = 4, PHY_GBCR = 9, PHY_PHYSR = 17,
    PHY_ADVERTISE_10_100_FULL = 0x0141, PHY_RESTART_AN = 0x1200
};
static inline bool eth_phy_id_ok(uint16_t id1, uint16_t id2)
{
    return id1 == 0x001c && (id2 & 0xfff0) == 0xc910;
}
static inline unsigned eth_phy_speed(uint16_t bmsr, uint16_t physr)
{
    // Both link and AN complete, plus resolved full-duplex link.
    if ((bmsr & 0x24) != 0x24 || (physr & 0x2c00) != 0x2c00)
        return 0;
    switch (physr >> 14) {
        case 0: return 10;
        case 1: return 100;
        default: return 0;
    }
}
#endif
