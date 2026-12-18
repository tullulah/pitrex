# client.mk — a PiTrex program that shares the board with the resident network monitor
# (netmon_client.h): include it from the program's own makefile BEFORE the SDK's pitrex.mk.
#
#   NETMON_DIR := <path to hardware/pitrex/netmon>
#   include $(NETMON_DIR)/client.mk
#   UVM2_SRCS += $(NETMON_CLIENT_SRCS)
#
# and call netmon_poll() every frame. netlog() lines go out through the monitor; a connection to
# a server is netmon_sock.h's.
NETMON_WIFI := $(NETMON_DIR)/../wifi
NETMON_CLIENT_SRCS := $(NETMON_DIR)/netmon_client.c $(NETMON_DIR)/netmon_sock.c $(addprefix $(NETMON_WIFI)/src/,sdmux.c sdhost.c sdio.c)
PITREX_CFLAGS  += -I$(NETMON_DIR) -I$(NETMON_WIFI)/src -I$(PITREX_BM)/pitrex/baremetal
PITREX_LDFLAGS += -Wl,--wrap=disk_read -Wl,--wrap=disk_write -Wl,--wrap=disk_ioctl \
                  -Wl,--wrap=disk_initialize -Wl,--wrap=disk_status
# the first Zero: the resident image is called instead of started on a core (local.h)
ifeq ($(PITREX_BOARD),zero1)
PITREX_CFLAGS  += -DNETMON_LOCAL
PITREX_LDFLAGS += -Wl,--wrap=RPI_AuxUartWrite
endif
