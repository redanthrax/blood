CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
echo-mini-emu: echo_mini_emu.c
	$(CC) $(CFLAGS) -o $@ echo_mini_emu.c -lunicorn -lz

clean:
	rm -f echo-mini-emu

.PHONY: clean
