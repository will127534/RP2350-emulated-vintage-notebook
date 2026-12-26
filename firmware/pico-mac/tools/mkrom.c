/* mkrom <raw rom> <out> : the Mac Plus ROM as umac's rom_patch() leaves it, for incbin/umac-rom.h (xxd -i < out).
 * Build on Linux: gcc -DSIM -DUMAC_MEMSIZE=8192 -DDISP_WIDTH=800 -DDISP_HEIGHT=600 -Iexternal/umac/include -o mkrom tools/mkrom.c external/umac/src/rom.c */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "rom.h"
int overlay; uint8_t *_ram_base, *_rom_base;
int main(int c, char **v)
{
        static uint8_t b[0x20000];
        FILE *f = fopen(v[1], "rb");
        if (!f || fread(b, 1, sizeof b, f) != sizeof b) { perror(v[1]); return 1; }
        fclose(f);
        if (rom_patch(b)) { puts("rom_patch failed"); return 1; }
        f = fopen(v[2], "wb"); fwrite(b, 1, sizeof b, f); fclose(f);
        return 0;
}
