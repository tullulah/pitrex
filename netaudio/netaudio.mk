# netaudio — sound from the network for a PiTrex program: a connection over the network
# monitor that is plain or TLS (conn), HTTP GET with redirects and places (http), and MP3 to
# the jack (stream). The internet radio (../radio) and the podcasts (../podcasts) are built
# on it. A program's Makefile:
#
#   NETAUDIO_DIR := <this folder>
#   include $(NETAUDIO_DIR)/netaudio.mk        (after netmon/client.mk)
#   UVM2_SRCS += $(NETAUDIO_SRCS)
#
# TLS is BearSSL (bearssl/, MIT; bearssl/VERSION says which), compiled whole: the linker keeps
# what is used. The roots it trusts are src/trust_anchors.c (make_trust_anchors.sh).
# test/: all of it on the Mac (`make -C test check`).
NETAUDIO_BEARSSL := $(NETAUDIO_DIR)/bearssl
NETAUDIO_SRCS := $(addprefix $(NETAUDIO_DIR)/src/,conn.c http.c stream.c trust_anchors.c) \
                 $(sort $(wildcard $(NETAUDIO_BEARSSL)/src/*.c $(NETAUDIO_BEARSSL)/src/*/*.c))
PITREX_CFLAGS += -I$(NETAUDIO_DIR)/src -I$(NETAUDIO_BEARSSL)/inc -I$(NETAUDIO_BEARSSL)/src
