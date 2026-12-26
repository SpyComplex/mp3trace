CFLAGS ?= -O3 -march=native
override CFLAGS += -std=gnu11 -ffast-math -Wall -DMINIMP3_FLOAT_OUTPUT
# The search of --deep comes from codectrace: https://github.com/SpyComplex/Codectrace
CODECTRACE ?= ../codectrace
SRC = main.c frames.c tags.c claims.c steps.c deep.c
SEARCH = $(addprefix $(CODECTRACE)/,lossy.c mdct.c mp3.c votes.c resample.c codectrace.h)

mp3trace: $(SRC) mp3trace.h minimp3.h $(SEARCH)
	$(CC) $(CFLAGS) -I$(CODECTRACE) -o $@ $(SRC) $(filter %.c,$(SEARCH)) -lfftw3f -lpthread -lm

# make test FILE=some-lossless-track.flac
test: mp3trace
	./test.sh "$(FILE)"

clean:
	rm -f mp3trace

.PHONY: test clean
