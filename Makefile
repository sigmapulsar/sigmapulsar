OMC ?= omc
SRC := $(sort $(wildcard src/*.om))

.PHONY: all clean

all: sigmapulsar

sigmapulsar: $(SRC)
	cat $(SRC) | $(OMC) > $@ && chmod +x $@

clean:
	rm -f sigmapulsar
