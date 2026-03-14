CC := clang
CFLAGS := -Wall -Wextra -Werror -O2
LDFLAGS := -framework IOKit -framework CoreFoundation

BIN := fanctl
HELPER := fanctld
SRC := fanctl.c
HELPER_SRC := fanctld.c
PREFIX ?= $(HOME)/.local/bin

.PHONY: all clean install

all: $(BIN) $(HELPER)

$(BIN): $(SRC)
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

$(HELPER): $(HELPER_SRC)
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

install: $(BIN) $(HELPER)
	mkdir -p "$(PREFIX)"
	cp "$(BIN)" "$(PREFIX)/$(BIN)"
	cp "$(HELPER)" "$(PREFIX)/$(HELPER)"
	ln -sf "$(PREFIX)/$(BIN)" "$(PREFIX)/fanmax"
	ln -sf "$(PREFIX)/$(BIN)" "$(PREFIX)/fanauto"
	ln -sf "$(PREFIX)/$(BIN)" "$(PREFIX)/fanstatus"

clean:
	rm -f $(BIN) $(HELPER)
