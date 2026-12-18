# net.mk — the network inside a PiTrex program (src/netsvc.h): include it from the
# program's own makefile BEFORE the SDK's pitrex.mk.
#
#   WIFI_DIR := <path to hardware/pitrex/wifi>
#   include $(WIFI_DIR)/net.mk
#   UVM2_SRCS += $(NET_SRCS)
#
# and call netsvc_start() once and netsvc_poll() every frame. The card keeps working with
# WiFi up because the linker routes FatFs's disk access through src/sdmux.c (--wrap).
NET_SRCS := $(addprefix $(WIFI_DIR)/,src/netsvc.c src/net.c src/load.c src/sdmux.c src/sdhost.c src/sdio.c \
              plan9/ether4330.c plan9/p9compat.c plan9/p9emmc.c)
PITREX_CFLAGS  += -I$(WIFI_DIR)/src -I$(WIFI_DIR)/plan9 -D__circle__ -DPITREX_JOIN \
                  -I$(PITREX_BM)/pitrex/baremetal
PITREX_LDFLAGS += -Wl,--wrap=disk_read -Wl,--wrap=disk_write -Wl,--wrap=disk_ioctl
