# netaudio on this machine: two harnesses.
#
# host (host.c): the radio's network and stream over a SIMULATED network, with the console's
#   own monitor code (its IP stack and TCP): the bytes over a lossy network, the stream played
#   through a redirect and compared with ffmpeg's decoding of the same recording. Two stations
#   are recorded once for it (other people's music: kept out of the repository).
#   x86_64 on purpose: the monitor's addresses are mapped where they are on the Pi, under 4 GB,
#   which an arm64 Mac does not allow (Rosetta runs it).
#
# realnet (realnet.c): conn, http and stream against REAL servers, the monitor's connection
#   played by a socket: TLS with real certificates, redirects, places (Range), ID3 tags, a
#   podcast episode heard in pieces with jumps and a pause, each piece found in ffmpeg's
#   decoding of the whole file (place.c).
#
#   make check       all of it
HERE   := $(abspath .)
PITREX := $(abspath ..)/..
SDK    := $(abspath ../../uvmc2-sdk)
BSSL   := ../bearssl
CC     := cc -arch x86_64
WARN   := -Wall -Wextra -Wno-unused-parameter
INCS   := -I../src -I$(BSSL)/inc -I$(PITREX)/netmon -I$(PITREX)/wifi/src -I$(SDK)/uvm2-sdk
CFLAGS := -O2 -g $(WARN) $(INCS) -DNETAUDIO_HOST_TEST -DNETAUDIO_HOST
NA     := ../src/stream.c ../src/http.c ../src/conn.c ../src/feed.c ../src/trust_anchors.c
SRCS   := host.c $(NA) $(PITREX)/netmon/sock.c $(PITREX)/netmon/netmon_sock.c $(PITREX)/wifi/src/net.c
NECTA  := http://necta.burn.net:8000/nectarine
RP     := http://stream.radioparadise.com/mp3-128
# A PODCAST'S EPISODE over https, through its four redirects (NPR's Planet Money, from its feed
# on 2026-12-08: 128 kbps MP3, 20 minutes); and a station over https
EPISODE := https://tracking.swap.fm/track/XvDEoI11TR00olTUO8US/prfx.byspotify.com/e/play.podtrac.com/npr-510289/npr.simplecastaudio.com/43b5acee-463e-4612-95ad-d2596d9dd337/episodes/8d760491-6c16-48ff-9f59-e4a0f4359191/audio/128/default.mp3?awCollectionId=43b5acee-463e-4612-95ad-d2596d9dd337&awEpisodeId=8d760491-6c16-48ff-9f59-e4a0f4359191&feed=hvWWWzRv&t=podcast&e=nx-s1-6065758&p=510289&d=1218&size=19499116
HTTPS_STATION := https://stream.radioparadise.com/mp3-128

.PHONY: all check check-sim check-real check-feeds
all: check
check: check-sim check-real check-feeds

build:
	mkdir -p build
build/bearssl.a: | build
	rm -rf build/bssl && mkdir -p build/bssl
	cd build/bssl && $(CC) -O2 -w -I$(abspath $(BSSL))/inc -I$(abspath $(BSSL))/src -c $(abspath $(wildcard $(BSSL)/src/*.c $(BSSL)/src/*/*.c))
	ar rcs $@ build/bssl/*.o
build/host: $(SRCS) build/bearssl.a | build
	$(CC) $(CFLAGS) -Wl,-pagezero_size,0x4000 -o $@ $(SRCS) build/bearssl.a
build/realnet: realnet.c $(NA) build/bearssl.a | build
	$(CC) $(CFLAGS) -o $@ realnet.c $(NA) build/bearssl.a
build/place: place.c | build
	cc -O2 $(WARN) -o $@ place.c
build/necta.cap: | build
	curl -s -i -m 20 -H "Icy-MetaData: 1" $(NECTA) -o $@ || test -s $@
build/rp.cap: | build
	curl -s -i -m 20 -H "Icy-MetaData: 1" $(RP) -o $@ || test -s $@
build/episode.mp3: | build
	curl -s -L -m 120 -A PiTrex/1.0 "$(EPISODE)" -o $@
build/episode.raw: build/episode.mp3
	ffmpeg -hide_banner -loglevel error -y -i $< -ar 32000 -ac 2 -f s16le $@

check-sim: build/host build/necta.cap build/rp.cap
	build/host tones
	build/host tcp build/necta.cap 0 > build/tcp0.log; tail -1 build/tcp0.log
	build/host tcp build/necta.cap 5 > build/tcp5.log; tail -1 build/tcp5.log
	build/host tcp build/rp.cap 15 > build/tcp15.log; tail -1 build/tcp15.log
	build/host stream build/necta.cap 3 192 build/necta.raw > build/necta.log; tail -1 build/necta.log
	python3 -I compare.py build/necta.cap build/necta.raw
	build/host stream build/rp.cap 3 128 build/rp.raw speaker > build/rp.log; tail -1 build/rp.log
	python3 -I compare.py build/rp.cap build/rp.raw

check-real: build/realnet build/place build/episode.mp3 build/episode.raw
	build/realnet get "$(EPISODE)" build/got.mp3 2> build/get.log
	cmp build/got.mp3 build/episode.mp3 && echo "get: the same bytes as curl's"
	SPEED=8 build/realnet play "$(EPISODE)" build/ep.raw "12,+300,12,-120,12,p,r,12,-60,12,+600,12,+3000,12" > build/ep.pieces 2> build/ep.log; tail -1 build/ep.log
	build/place build/episode.raw build/ep.raw build/ep.pieces
	build/realnet play "$(HTTPS_STATION)" build/live.raw "15" live > /dev/null 2> build/live.log; tail -1 build/live.log

# THE FEED READER (feed.c) against Python's XML parser, on the podcasts' built-in feeds as they
# are today, each read in pieces of random size five ways (feedcheck.c, compare_feed.py)
PODCASTS := ../../podcasts/podcasts.cfg
build/feedcheck: feedcheck.c ../src/feed.c ../src/feed.h | build
	cc -O1 $(WARN) -I../src -o $@ feedcheck.c ../src/feed.c
check-feeds: build/feedcheck
	@mkdir -p build/feeds
	@grep -v '^#' $(PODCASTS) | while IFS='|' read name url; do \
	    f=build/feeds/$$(echo "$$name" | tr ' ' _).xml; \
	    curl -s -L -m 60 -A PiTrex/1.0 "$$url" -o $$f || exit 1; \
	    for seed in 1 2 3 4 5; do build/feedcheck $$f $$seed > $$f.out && python3 -I compare_feed.py $$f $$f.out || exit 1; done | sort -u; \
	  done
