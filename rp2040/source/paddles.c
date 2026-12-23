#include "paddles.h"
#include "protocol.h"

bool paddles_frame(unsigned index, uint8_t *selector, uint8_t *value)
{
    static const uint8_t setup[PADDLE_SETUP_FRAMES][2] = {
        {SPI_PDL0, 128}, {SPI_PDL1, 128}, {SPI_PDL2, 128},
        {SPI_PDL3, 128}, {SPI_BUTTONS, 0},
    };
    if (index >= PADDLE_SETUP_FRAMES)
        return false;
    *selector = setup[index][0];
    *value = setup[index][1];
    return true;
}