/* From the project root:
 * gcc -std=c99 -O2 -Werror=array-bounds -Idsp061 test/volume.c \
 *     dsp061/nc3000_dsp.c dsp061/spce061a.c dsp061/unsp.c -o out/volume.exe
 * out/volume.exe
 */
#include <assert.h>
#include <string.h>
#include "nc3000_dsp.h"

int main(void)
{
    static spce_t m;
    nc3000_link_t link;
    for (unsigned level = 0; level <= UINT8_MAX; ++level) {
        memset(&m, 0, sizeof m);
        /* Masking the host address into DSP RAM would give a bogus cap. */
        m.cpu.ram[0x0A98 & 0x7FF] = 1;
        n3_init(&link, &m, 0);
        link.gap = 0; /* Inspect both UART bytes before the DSP runs. */
        assert(n3_volume(&link, (uint8_t)level));
        assert(m.uart_rx_head == 2);
        assert(m.uart_rx_fifo[0] == 0x44);
        assert(m.uart_rx_fifo[1] == (level < 16 ? level : 15));
    }
    return 0;
}
