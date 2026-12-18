/* netmon.ld — the monitor's image: the table at NETMON_BASE (its room only: the image
 * file starts with it, as zeros), core 2's entry at NETMON_ENTRY, then the program. */
ENTRY(_start)
SECTIONS
{
    . = 0x06000000;
    .table : { . += 0x10000; }          /* struct netmon_table (netmon.h): 33 KB of the 64 */
    . = 0x06010000;
    .text : { KEEP(*(.start)) *(.text .text.* .gnu.linkonce.t.*) *(.rodata .rodata.* .gnu.linkonce.r.*) *(.glue_7 .glue_7t .vfp11_veneer .v4_bx) }
    .ARM.exidx : { *(.ARM.exidx* .gnu.linkonce.armexidx.*) }
    . = ALIGN(8);
    __data_start = .;
    /* THE WIFI SIDE'S OWN, first in each (not recv.o's: a transfer in progress outlives a
     * restart of the WiFi side, netsvc.c's stall recovery): put back as built when it is turned on again in the
     * same life (netsvc.c, wifi_fresh), Bluetooth's left as they are */
    .data : { __wifi_data_start = .; *ether4330.o(.data .data.*) *p9emmc.o(.data .data.*) *sdio.o(.data .data.*) *net.o(.data .data.*) *sock.o(.data .data.*) *netsvc.o(.data .data.*) . = ALIGN(4); __wifi_data_end = .;
              *(.data .data.*) . = ALIGN(4); }
    __data_end = .;
    __bss_start = .;
    .bss : { __wifi_bss_start = .; *ether4330.o(.bss .bss.* COMMON) *p9emmc.o(.bss .bss.* COMMON) *sdio.o(.bss .bss.* COMMON) *net.o(.bss .bss.* COMMON) *sock.o(.bss .bss.* COMMON) *netsvc.o(.bss .bss.* COMMON) . = ALIGN(4); __wifi_bss_end = .;
             *(.bss .bss.* COMMON) . = ALIGN(4); }
    __bss_end = .;
    __data_keep = .;
    . += SIZEOF(.data);
    . = ALIGN(16);
    __heap_start = .;
    __stack_top = 0x07F00000;
    /DISCARD/ : { *(.ARM.attributes) *(.comment) }
}
