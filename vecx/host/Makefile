# The emulator core of ports/vecx on the host (bench.c says what for).
#   make            ./bench
#   make sanitize   ./bench_san, the same with the undefined-behaviour sanitizer
# The generated source is the port's: run `make pitrex` one level up first.
PITREX_BM ?= $(abspath ../../build/baremetal)
VECX      := $(PITREX_BM)/vectrexBase
SRCS      := bench.c ../vecx_text.c ../build_pitrex/gen/vecx_psg.c ../build_pitrex/gen/vecx_via.c ../build_pitrex/gen/vecx_edac.c $(addprefix $(VECX)/, e6809.c e8910.c)
FLAGS     := -O1 -g -std=gnu11 -fgnu89-inline -w -Wno-implicit-function-declaration -Wno-implicit-int \
             -Istub -I$(VECX) -DVECX_HOST -include ../vecx_seams.h

bench: $(SRCS) ../vecx_seams.h
	$(CC) $(FLAGS) $(SRCS) -o $@
.PHONY: sanitize
sanitize: bench_san
bench_san: $(SRCS) ../vecx_seams.h
	$(CC) $(FLAGS) -fsanitize=undefined $(SRCS) -o $@
