# the program's arithmetic on the Mac: the route parsed from a saved JSON, the built-in one, the
# cache, the date, and frames as SVG (test/out/). ROUTE_JSON: a copy of ROUTE_URL's answer.
SDK := ../../uvmc2-sdk
ROUTE_JSON ?=
check:
	mkdir -p out
	cc -std=c11 -O1 -Wall -Wno-unused-function -I$(SDK)/uvm2-sdk -I../../netmon -I../../netaudio/src -I../src \
	   -DUVM2_HOST -DUVM2_PITREX -DUVM2_DUAL_CORE host.c -lm -o out/host
	./out/host $(ROUTE_JSON) out
